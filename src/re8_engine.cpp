#include "re8_engine.h"
#include "config.h"
#include "hooks_util.h"
#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <mutex>

namespace {

// Verified RVAs for re8.exe v1.1.0.3 (April 2023 Gold Edition, 214,705,792 bytes)
constexpr uintptr_t RVA_GLOBAL_RENDERER          = 0x0C49F270;
constexpr uintptr_t RVA_GLOBAL_SHADOW_MGR        = 0x0C49F230;
constexpr uintptr_t RVA_GLOBAL_MESH_MGR          = 0x0C49F240;
constexpr uintptr_t RVA_GLOBAL_PRIMITIVE_MGR     = 0x0C49F258;
constexpr uintptr_t RVA_GLOBAL_TEX_MGR           = 0x0C49F288;
constexpr uintptr_t RVA_GLOBAL_SPEEDTREE_MGR     = 0x0C49F048;

constexpr uintptr_t RVA_FN_GET_FSR_SCALE         = 0x049A7D30;
constexpr uintptr_t RVA_FN_SHADOW_CAST_DRAW      = 0x049C6A30;
constexpr uintptr_t RVA_FN_APPLY_GEOMETRY_AO     = 0x049B23A0;
constexpr uintptr_t RVA_FN_GET_GAO_CONTROLLER    = 0x04AD64A0;
constexpr uintptr_t RVA_FN_FIND_SCENE_COMPONENT  = 0x0415AE00;
constexpr uintptr_t RVA_TYPEINFO_GAO_CTRL        = 0x0C78DB50;
constexpr uintptr_t RVA_FN_VOLFOG_DRAW           = 0x04B216C0;
constexpr uintptr_t RVA_FN_VOLFOG_UPDATE         = 0x04B22A40;
constexpr uintptr_t RVA_FN_CLOUDSCAPE_DRAW       = 0x04B27960;
constexpr uintptr_t RVA_FN_GROUND_GET_PSO        = 0x042FF760;
constexpr uintptr_t RVA_FN_DEFERRED_LIGHT_DRAW   = 0x049C0110;
constexpr uintptr_t RVA_FN_ATMO_IS_RENDERING     = 0x04ADAAF0;
constexpr uintptr_t RVA_FN_MESH_SMALL_OBJ_CULL   = 0x04A97640;
constexpr uintptr_t RVA_FN_MESH_CALC_BASE_LOD    = 0x049F6F40;
constexpr uintptr_t RVA_FN_MESH_QUEUE_ENQUEUE    = 0x00B731C0;

constexpr uintptr_t RVA_FN_SET_DYNAMIC_SHADOW    = 0x049E8E10;
constexpr uintptr_t RVA_FN_SHADOW_SET_MAP_SIZE   = 0x04ABBFE0;
constexpr uintptr_t RVA_FN_SHADOW_SET_MODE       = 0x0493A9A0;
constexpr uintptr_t RVA_FN_SHADOW_SET_PREC       = 0x04ABBFA0;
constexpr uintptr_t RVA_FN_LIGHT_SET_CULL_RES    = 0x04ABAA00;
constexpr uintptr_t RVA_FN_LIGHT_SET_VFX_OCC     = 0x04ABA9B0;
constexpr uintptr_t RVA_FN_RC_SET_AA             = 0x049EC480;
constexpr uintptr_t RVA_FN_RC_SET_MESH_QUAL      = 0x049EC650;
constexpr uintptr_t RVA_FN_RC_SET_SHADOW_QUAL    = 0x049EC8B0;
constexpr uintptr_t RVA_FN_RC_SET_TEX_MIP_BIAS   = 0x049EC990;
constexpr uintptr_t RVA_FN_RC_SET_TEX_QUAL       = 0x049ECA70;
constexpr uintptr_t RVA_FN_RC_SET_TRANS_QUAL     = 0x049ECB50;
constexpr uintptr_t RVA_FN_RC_SET_VRS            = 0x049ECBD0;
constexpr uintptr_t RVA_FN_RC_SET_EFFECT_VOL     = 0x049EC510;
constexpr uintptr_t RVA_FN_RC_SET_FRAMERATE      = 0x049EC610;
constexpr uintptr_t RVA_FN_VF_SET_ENABLED        = 0x04B21D00;
constexpr uintptr_t RVA_FN_VF_SET_SHADOW_EN      = 0x04B21EA0;
constexpr uintptr_t RVA_FN_VF_SET_CULL_DIST      = 0x04B21D10;
constexpr uintptr_t RVA_FN_VF_SET_TEX_SIZE       = 0x04B21F60;

// Verified RenderLayer vtable RVAs (re8.exe v1.1.0.3)
constexpr uintptr_t RVA_VT_SHADOW_CAST           = 0x072E90B0;
constexpr uintptr_t RVA_FN_SHADOW_CAST_LAYER_DRAW= 0x049C8310;
constexpr uintptr_t RVA_FN_SHADOW_CAST_LAYER_UPD = 0x049C88A0;
constexpr uintptr_t RVA_VT_CUBEMAP_RECAPTURE     = 0x072EA088;
constexpr uintptr_t RVA_FN_CUBEMAP_RECAPTURE_UPD = 0x049D5620;
constexpr uintptr_t RVA_VT_CUBEMAP_REFILTER      = 0x072EA008;
constexpr uintptr_t RVA_FN_CUBEMAP_REFILTER_DRAW = 0x049D3450;

// via::render::Renderer offsets
constexpr uintptr_t OFF_R_ROOT_LAYER             = 0x2D68;
constexpr uintptr_t OFF_R_SMALL_CULL_EN          = 0x428E;
constexpr uintptr_t OFF_R_SMALL_CULL_RATIO       = 0x42A0;
constexpr uintptr_t OFF_R_SHADOW_LOD_BIAS        = 0x42B4;
constexpr uintptr_t OFF_R_TEX_BIAS               = 0x42B8;
constexpr uintptr_t OFF_R_TEX_CUT_BIAS           = 0x42BC;
constexpr uintptr_t OFF_R_TEX_LOW_MEM_MODE       = 0x42C2;
constexpr uintptr_t OFF_R_SHADOW_CACHE_EN        = 0x42C3;
constexpr uintptr_t OFF_R_SST_CULL_EN            = 0x42C4;
constexpr uintptr_t OFF_R_DYNAMIC_SHADOW_EN      = 0x42C5;
constexpr uintptr_t OFF_R_SWING_ON_SHADOW_EN     = 0x42C6;
constexpr uintptr_t OFF_R_USER_VS_ON_SHADOW_EN   = 0x42C7;
constexpr uintptr_t OFF_R_SWING_EN               = 0x42C9;
constexpr uintptr_t OFF_R_SWING_UPDATE           = 0x42CA;
constexpr uintptr_t OFF_R_FXAA_EN                = 0x42CB;
constexpr uintptr_t OFF_R_RESPONSIVE_AA_EN       = 0x42CC;
constexpr uintptr_t OFF_R_EFFECT_SSR_EN          = 0x42CD;
constexpr uintptr_t OFF_R_EFFECT_MESH_LIGHT_EN   = 0x42CE;
constexpr uintptr_t OFF_R_REDUCED_TRANSPARENT    = 0x42D4;
constexpr uintptr_t OFF_R_ASYNC_EN_CUR           = 0x42D8;
constexpr uintptr_t OFF_R_ASYNC_EN_REQ           = 0x42D9;
constexpr uintptr_t OFF_R_IMAGE_QUALITY_RATE     = 0x42E4;
constexpr uintptr_t OFF_R_USE_CAS                = 0x42F0;
constexpr uintptr_t OFF_R_FOLIAGE_V2             = 0x42F1;
constexpr uintptr_t OFF_R_GEOM_AO_QUALITY        = 0x42F4;
constexpr uintptr_t OFF_R_LOD_SETTINGS_PTR       = 0x4320;
constexpr uintptr_t OFF_R_RENDER_CONFIG_PTR      = 0x4AC8;

// via::render::RenderConfig offsets
constexpr uintptr_t OFF_RC_UPSCALE_TYPE          = 0x10;
constexpr uintptr_t OFF_RC_EFFECT_VOLUME         = 0x14;
constexpr uintptr_t OFF_RC_RENDERING_METHOD      = 0x18;
constexpr uintptr_t OFF_RC_FRAMERATE_SETTING     = 0x1C;
constexpr uintptr_t OFF_RC_ANTI_ALIASING         = 0x20;
constexpr uintptr_t OFF_RC_DEINTERLACE_TYPE      = 0x24;
constexpr uintptr_t OFF_RC_FIDELITYFX_CAS        = 0x28;
constexpr uintptr_t OFF_RC_SHADOW_QUALITY        = 0x34;
constexpr uintptr_t OFF_RC_CONTACT_SHADOW        = 0x38;
constexpr uintptr_t OFF_RC_TRANSPARENT_QUAL      = 0x3C;
constexpr uintptr_t OFF_RC_MESH_QUALITY          = 0x40;
constexpr uintptr_t OFF_RC_TEXTURE_QUAL          = 0x44;
constexpr uintptr_t OFF_RC_AO_SETTING            = 0x48;
constexpr uintptr_t OFF_RC_SSSSS_SETTING         = 0x4C;
constexpr uintptr_t OFF_RC_SSR_SETTING           = 0x50;
constexpr uintptr_t OFF_RC_LENS_DISTORTION       = 0x54;
constexpr uintptr_t OFF_RC_VRS_SETTING           = 0x58;
constexpr uintptr_t OFF_RC_MOTION_BLUR           = 0x86;
constexpr uintptr_t OFF_RC_DOF                   = 0x87;
constexpr uintptr_t OFF_RC_GOD_RAY               = 0x88;
constexpr uintptr_t OFF_RC_BLOOM                 = 0x89;
constexpr uintptr_t OFF_RC_LENS_FLARE            = 0x8A;
constexpr uintptr_t OFF_RC_CHROMATIC_AB          = 0x8B;
constexpr uintptr_t OFF_RC_FILM_GRAIN            = 0x8C;

uintptr_t g_re8Base = 0;
std::atomic<float> g_activeScale{ 0.48f };

using FnShadowCastDraw = uint8_t(__fastcall*)(void* ctxPair, void* shadowTarget);
using FnApplyGeomAO    = void(__fastcall*)(void* a1, void* a2, void* a3, void* a4, void* a5, uint32_t a6, uint32_t a7, void* a8);
using FnFindSceneComp  = void**(__fastcall*)(void* typeInfo, void* scene);
using FnVolFogDraw     = void(__fastcall*)(void* rcx, void* rdx, void* r8);
using FnVolFogUpdate   = void(__fastcall*)(void* rcx, void* rdx, void* r8);
using FnCloudscapeDraw = void(__fastcall*)(void* rcx, void* rdx, void* r8);
using FnDeferredLightDraw = void(__fastcall*)(uint8_t* self, void* ctx, void* r8, void* r9, uintptr_t a5, uintptr_t a6, uintptr_t a7);
using FnSetDynShadow   = void(__fastcall*)(void* renderer, uint8_t enable);
using FnSetShadowSz    = void(__fastcall*)(void* shadowMgr, uint32_t size);
using FnSetShadowMd    = void(__fastcall*)(void* shadowMgr, int mode);
using FnSetShadowPrec  = void(__fastcall*)(void* shadowMgr, int prec);
using FnSetLightCullRes= void(__fastcall*)(void* shadowMgr, int res);
using FnSetVfxDepthOcc = void(__fastcall*)(void* shadowMgr, uint8_t enable);
using FnSetAA          = void(__fastcall*)(void* rc, int aa);
using FnSetMeshQ       = void(__fastcall*)(void* rc, int q);
using FnSetShadowQ     = void(__fastcall*)(void* rc, int q);
using FnSetTexQ        = void(__fastcall*)(void* rc, int q);
using FnSetTexMipBias  = void(__fastcall*)(void* rc, uint32_t bias);
using FnSetTransQ      = void(__fastcall*)(void* rc, int q);
using FnSetVRS         = void(__fastcall*)(void* rc, int vrs);
using FnSetEffVol      = void(__fastcall*)(void* rc, float v);
using FnVFSetEnabled   = void(__fastcall*)(void* vf, uint8_t enable);
using FnVFSetShadow    = void(__fastcall*)(void* vf, uint8_t enable);
using FnVFSetCull      = void(__fastcall*)(void* vf, float dist);
using FnVFSetTexSz     = void(__fastcall*)(void* vf, uint32_t sz);

struct MeshCullCtx {
    const uint8_t* const* ppMeshFlags;     // +0x00 (&rbp[0x40] -> &flags[batchStart])
    const uint8_t*        pViewData;       // +0x08 (+0xA4 = viewMask)
    const float*          pWorldAabbs;     // +0x10 (&rbp[0x130], 8 floats/mesh: min.xyz,pad,max.xyz,pad)
    const float*          pViewProj;       // +0x18 (4x4 ViewProj)
    const float*          pSceneThresh;    // +0x20 (&rbp[0x04])
    float*                pMeshCullScale;  // +0x28 (&rbp[0xF0], caller thread-local stack float[16])
    uint64_t* const*      ppOutVisMasks;   // +0x30 (&rbp[0x08])
    const uint32_t*       pViewIdx;        // +0x38 (&rbp[0x00])
};

using FnMeshSmallObjCull = void(__fastcall*)(MeshCullCtx* ctx, uint32_t idx);
using FnMeshCalcBaseLod  = uint8_t(__fastcall*)(const uint8_t* mesh, const float* center, const void* viewLodData);
using FnMeshQueueEnqueue = void(__fastcall*)(void* queue, const uint32_t* pCmd);
using FnLayerIsEn        = uint8_t(__fastcall*)(void* self);
using FnLayerDraw        = void(__fastcall*)(void* self, void* ctx);
using FnLayerUpdate      = void(__fastcall*)(void* self);

FnShadowCastDraw   g_origShadowCastDraw       = nullptr;
FnLayerDraw        g_origShadowCastLayerDraw  = nullptr;
FnLayerUpdate      g_origShadowCastLayerUpd   = nullptr;
FnApplyGeomAO      g_origApplyGeomAO          = nullptr;
FnVolFogDraw       g_origVolFogDraw           = nullptr;
FnVolFogUpdate     g_origVolFogUpdate         = nullptr;
FnCloudscapeDraw   g_origCloudscapeDraw       = nullptr;
FnDeferredLightDraw g_origDeferredLightDraw   = nullptr;
FnLayerUpdate      g_origCubemapRecaptureUpd  = nullptr;
FnLayerDraw        g_origCubemapReFilterDraw  = nullptr;
FnMeshSmallObjCull g_origMeshSmallObjCull     = nullptr;
FnMeshCalcBaseLod  g_origMeshCalcBaseLod      = nullptr;
std::atomic<uint64_t> g_shadowDrawsSkipped{ 0 };
std::atomic<uint64_t> g_shadowLayerSkips{ 0 };
std::atomic<uint64_t> g_gaoSkips{ 0 };
std::atomic<uint64_t> g_cubemapSkips{ 0 };
std::atomic<uint64_t> g_cloudSkips{ 0 };
std::atomic<uint64_t> g_groundBilinHits{ 0 };
std::atomic<uint64_t> g_sdsmBypassHits{ 0 };
std::atomic<uint32_t> g_fsrResizeCount{ 0 };
std::atomic<bool>     g_volFogForcedOff{ false };
std::atomic<int>      g_visDiagMode{ 0 };
std::atomic<bool>     g_cullDiagCapture{ false };
std::atomic<float>    g_gpuPressure{ 0.0f };
std::atomic<bool>     g_adaptiveFxaaPaused{ false };
std::atomic<bool>     g_adaptiveCasPaused{ false };

// Zero-overhead 1-frame culling & LOD diagnostics (only populated during F8 / deep-profile capture!)
struct CullDiagStats {
    std::atomic<uint32_t> calls{ 0 };
    std::atomic<uint32_t> ok{ 0 };
    std::atomic<uint32_t> skipMask{ 0 };
    std::atomic<uint32_t> skipZero{ 0 };
    std::atomic<uint32_t> skipShadowView{ 0 };
    std::atomic<uint32_t> failOrSeh{ 0 };
    std::atomic<uint32_t> metaOk{ 0 };
    std::atomic<uint32_t> metaFail{ 0 };
    std::atomic<uint32_t> tierCount[5];
    std::atomic<uint32_t> tierCulled[5];
    std::atomic<uint32_t> totalCulled{ 0 };
    std::atomic<uint32_t> lodCalls{ 0 };
    std::atomic<uint32_t> lodPromoted{ 0 };
    std::atomic<uint32_t> lod1L{ 0 };    // numLods < 2
    std::atomic<uint32_t> lodFx{ 0 };    // overrideLod / FixedLod
    std::atomic<uint32_t> lodMx{ 0 };    // already at >= maxValidLod
    std::atomic<uint32_t> lodEm{ 0 };    // maxValidLod == 0 (empty last LOD or 2-LOD skinned)
    std::atomic<uint32_t> lodS0{ 0 };    // eligible but kept at baseLod (near camera / metric low)
    std::atomic<uint32_t> lodEr{ 0 };    // invalid ptr or SEH
    std::atomic<uint32_t> minThreshBits{ 0x7F800000u }; // +inf
    std::atomic<uint32_t> maxThreshBits{ 0u };
    std::atomic<uint32_t> minScaleBits{ 0x7F800000u };  // +inf
    std::atomic<uint32_t> maxScaleBits{ 0u };
    std::atomic<uint32_t> capturedFrames{ 0 };

    void Reset() {
        calls.store(0, std::memory_order_relaxed);
        ok.store(0, std::memory_order_relaxed);
        skipMask.store(0, std::memory_order_relaxed);
        skipZero.store(0, std::memory_order_relaxed);
        skipShadowView.store(0, std::memory_order_relaxed);
        failOrSeh.store(0, std::memory_order_relaxed);
        metaOk.store(0, std::memory_order_relaxed);
        metaFail.store(0, std::memory_order_relaxed);
        for (int i = 0; i < 5; ++i) {
            tierCount[i].store(0, std::memory_order_relaxed);
            tierCulled[i].store(0, std::memory_order_relaxed);
        }
        totalCulled.store(0, std::memory_order_relaxed);
        lodCalls.store(0, std::memory_order_relaxed);
        lodPromoted.store(0, std::memory_order_relaxed);
        lod1L.store(0, std::memory_order_relaxed);
        lodFx.store(0, std::memory_order_relaxed);
        lodMx.store(0, std::memory_order_relaxed);
        lodEm.store(0, std::memory_order_relaxed);
        lodS0.store(0, std::memory_order_relaxed);
        lodEr.store(0, std::memory_order_relaxed);
        minThreshBits.store(0x7F800000u, std::memory_order_relaxed);
        maxThreshBits.store(0u, std::memory_order_relaxed);
        minScaleBits.store(0x7F800000u, std::memory_order_relaxed);
        maxScaleBits.store(0u, std::memory_order_relaxed);
    }
} g_cullDiag;

static void AtomicMinFloat(std::atomic<uint32_t>& dst, float v) {
    if (v < 0.0f || !(v == v)) return;
    uint32_t vb = 0;
    memcpy(&vb, &v, sizeof(vb));
    uint32_t cur = dst.load(std::memory_order_relaxed);
    while (vb < cur && !dst.compare_exchange_weak(cur, vb, std::memory_order_relaxed)) {}
}

static void AtomicMaxFloat(std::atomic<uint32_t>& dst, float v) {
    if (v < 0.0f || !(v == v)) return;
    uint32_t vb = 0;
    memcpy(&vb, &v, sizeof(vb));
    uint32_t cur = dst.load(std::memory_order_relaxed);
    while (vb > cur && !dst.compare_exchange_weak(cur, vb, std::memory_order_relaxed)) {}
}

static float BitsToFloat(uint32_t b) {
    float f = 0.0f;
    memcpy(&f, &b, sizeof(f));
    return f;
}

// Thread-safe cleared shadow RenderTarget cache (invalidated on shadowGen change or leaving ShadowMode::Off)
constexpr size_t kMaxClearedShadowRts = 256;
std::mutex g_shadowRtMutex;
void*      g_clearedShadowRts[kMaxClearedShadowRts] = {};
std::atomic<size_t> g_clearedShadowRtCount{ 0 };
uint32_t   g_clearedShadowGen = 0;

bool g_hooksVerified = false;
bool g_vanillaCaptured = false;
ShadowMode g_lastAppliedShadowMode = ShadowMode::Vanilla;
uint32_t g_lastAppliedShadowSize = 0;
uint32_t g_enforcerCounter = 0;
float g_lastPushedScale = -1.0f;
int32_t g_activeFsrSlot = 4; // Alternates 4 <-> 3 ONLY when scale changes so layer.Scene resizes cleanly!
bool g_pendingFsrSettle = false;
float g_pendingFsrSettleScale = 0.66f;

struct VanillaSnapshot {
    float imageQualityRate = 1.0f;
    uint8_t shadowCacheEn = 1;
    uint8_t sstCullEn = 1;
    uint8_t dynamicShadow = 1;
    uint8_t smallObjCullEn = 0;
    float smallObjCullRatio = 0.0f;
    float defaultShadowLodBias = 0.0f;
    uint8_t meshCpuCullEn = 1;
    uint8_t meshZPrepassDis = 0;
    uint8_t meshGpuShadowCull = 1;
    uint8_t meshGpuShadowNonSkinCull = 1;
    int32_t meshLodBias = 0;
    float meshLodScale = 1.0f;
    uint32_t maxDynShadowUpdate = 32;
    int32_t fwdLightingLevel = 1;
    int32_t shadowPrecision = 0;
    int32_t lightCullingRes = 0;
    uint8_t vfxDepthOcclusion = 1;
    float   lightEffectiveRangeScale = 1.0f;
    bool    speedTreeCaptured = false;
    uint8_t speedTreeWind = 1;
    uint8_t speedTreeGust = 1;
    uint8_t primDisableAllShadow = 0;
    int32_t primParticleLightRes = 0;
    int32_t texBias = 0;
    int32_t texCutBias = 4;
    uint8_t swingEn = 1;
    uint8_t swingUpdate = 1;
    uint8_t swingOnShadow = 1;
    uint8_t userVsOnShadow = 1;
    uint8_t fxaa = 0;
    uint8_t responsiveAA = 1;
    uint8_t effectSSR = 1;
    uint8_t effectMeshLight = 1;
    int32_t reducedTransparent = 0;
    uint8_t asyncEn = 1;
    uint8_t useCAS = 0;
    uint8_t foliageV2 = 1;
    int32_t geomAO = 0;
    float lodMax = 0.0f;
    float lodMin = 0.0f;
    // RenderConfig
    int32_t rcUpscale = 0;
    float rcEffectVol = 1.0f;
    int32_t rcRenderMethod = 0;
    int32_t rcAA = 1;
    int32_t rcDeinterlace = 0;
    int32_t rcCAS = 0;
    int32_t rcShadowQ = 1;
    int32_t rcContactShadow = 0;
    int32_t rcTransparentQ = 5;
    int32_t rcMeshQ = 1;
    int32_t rcTexQ = 2;
    uint32_t texMgrMipBias = 0;
    int32_t rcAO = 0;
    int32_t rcSSSSS = 0;
    int32_t rcSSR = 0;
    int32_t rcLensDistort = 0;
    int32_t rcVRS = 0;
    uint8_t rcMotionBlur = 0;
    uint8_t rcDoF = 0;
    uint8_t rcGodRay = 0;
    uint8_t rcBloom = 0;
    uint8_t rcLensFlare = 0;
    uint8_t rcChromatic = 0;
    uint8_t rcFilmGrain = 0;
} g_vanilla;

inline bool IsValidPtr(uintptr_t p) {
    return p >= 0x10000ULL && p < 0x00007FFFFFFFFFFFULL;
}

// =========================================================================
// Detour 1: getFSRScale (RVA 0x049A7D30)
// Allows arbitrary & dynamic render scale WHILE using AMD FSR 1.0 EASU+RCAS!
// =========================================================================
float __fastcall hk_GetFSRScale(int upscaleType) {
    if (upscaleType == 0) return 1.0f;
    if (g_cfg.preset != 0 && g_cfg.forceFSR) {
        return std::clamp(g_activeScale.load(std::memory_order_relaxed), 0.20f, 1.0f);
    }
    switch (upscaleType) {
        case 1: return 0.76923077f; // UltraQuality
        case 2: return 0.66666669f; // Quality
        case 3: return 0.58823532f; // Balanced
        case 4: return 0.50000000f; // Performance
        default: return 1.0f;
    }
}

// =========================================================================
// Detour 2 & 3: VolumetricFog Draw & Update (RVA 0x04B216C0 / 0x04B22A40)
// Also sets VolumetricFog->mEnabled (+0x5B4) = 0 when OFF so lighting shaders
// NEVER sample an unrendered/uninitialized 3D fog froxel texture!
// =========================================================================
static void SetVolFogEnabledSafe(void* vfCtrl, uint8_t en) {
    __try {
        if (!IsValidPtr((uintptr_t)vfCtrl)) return;
        auto fnSetEn = reinterpret_cast<FnVFSetEnabled>(g_re8Base + RVA_FN_VF_SET_ENABLED);
        fnSetEn(vfCtrl, en);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static void ApplyVolFogUltraLowSafe(void* vfCtrl) {
    __try {
        if (!IsValidPtr((uintptr_t)vfCtrl)) return;
        auto fnShadow = reinterpret_cast<FnVFSetShadow>(g_re8Base + RVA_FN_VF_SET_SHADOW_EN);
        auto fnCull   = reinterpret_cast<FnVFSetCull>(g_re8Base + RVA_FN_VF_SET_CULL_DIST);
        auto fnTexSz  = reinterpret_cast<FnVFSetTexSz>(g_re8Base + RVA_FN_VF_SET_TEX_SIZE);
        fnShadow(vfCtrl, 0);
        fnCull(vfCtrl, 20.0f);
        fnTexSz(vfCtrl, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall hk_VolFogDraw(void* rcx, void* rdx, void* r8) {
    VolFogMode mode = g_cfg.volFog;
    if (mode == VolFogMode::Off) {
        SetVolFogEnabledSafe(rcx, 0);
        g_volFogForcedOff.store(true, std::memory_order_relaxed);
        return;
    }
    if (g_volFogForcedOff.exchange(false, std::memory_order_relaxed)) {
        SetVolFogEnabledSafe(rcx, 1);
    }
    if (mode == VolFogMode::UltraLow) {
        ApplyVolFogUltraLowSafe(rcx);
    }
    if (g_origVolFogDraw) g_origVolFogDraw(rcx, rdx, r8);
}

void __fastcall hk_VolFogUpdate(void* rcx, void* rdx, void* r8) {
    VolFogMode mode = g_cfg.volFog;
    if (mode == VolFogMode::Off) {
        SetVolFogEnabledSafe(rcx, 0);
        g_volFogForcedOff.store(true, std::memory_order_relaxed);
        return;
    }
    if (g_volFogForcedOff.exchange(false, std::memory_order_relaxed)) {
        SetVolFogEnabledSafe(rcx, 1);
    }
    if (mode == VolFogMode::UltraLow) {
        ApplyVolFogUltraLowSafe(rcx);
    }
    if (g_origVolFogUpdate) g_origVolFogUpdate(rcx, rdx, r8);
}

// =========================================================================
// Detour 4: Atmosphere::isRenderingEnabled (RVA 0x04ADAAF0)
// =========================================================================
static uint8_t EvalAtmosphereSafe(void* thisPtr) {
    __try {
        if (!IsValidPtr((uintptr_t)thisPtr)) return 0;
        uint8_t* r = *reinterpret_cast<uint8_t**>(reinterpret_cast<uint8_t*>(thisPtr) + 0x30);
        if (!IsValidPtr((uintptr_t)r)) return 0;
        AtmosphereMode m = g_cfg.atmosphere;
        if (m == AtmosphereMode::Off) return 0;
        if (m == AtmosphereMode::FastSky) {
            // Keep sky dome (+0x355), disable expensive aerial perspective scattering (+0x356)
            r[0x356] = 0;
        }
        if (r[0x354] == 0) return 0;
        if (r[0x357] == 0) return 0;
        if (r[0x355] != 0 || r[0x356] != 0) return 1;
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uint8_t __fastcall hk_AtmosphereIsRenderingEnabled(void* thisPtr) {
    return EvalAtmosphereSafe(thisPtr);
}

// =========================================================================
// Detour 4b: Cloudscape::draw (RVA 0x04B27960)
// Eliminates expensive 3D volumetric cloud raymarching (RenderCloudscape +
// ApplyCloudscape compute dispatches in outdoor open areas) when Atmosphere
// is FastSky/Off, keeping the Atmosphere procedural sky dome 100% intact!
// Uses the exact same early-return path as Cloudscape.Enabled == false (0x04B27976).
// =========================================================================
void __fastcall hk_CloudscapeDraw(void* self, void* viewList, void* renderCtx) {
    if (g_cfg.preset != 0 && g_cfg.atmosphere != AtmosphereMode::Vanilla) {
        g_cloudSkips.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (g_origCloudscapeDraw) g_origCloudscapeDraw(self, viewList, renderCtx);
}

// =========================================================================
// Detour 4c: GroundManagerImpl::getPSO (RVA 0x042FF760)
// Redirects heavy multi-tap terrain splat shaders (0xC Near / 0xF Far) to
// RE8's built-in Bilinear terrain shaders (0xE / 0x11) ONLY when the target
// PSO slot is verified non-null -> cuts open-world Ground texture bandwidth!
// =========================================================================
static void* EvalGroundGetPsoSafe(uint8_t* impl, uint32_t idx) {
    __try {
        if (!IsValidPtr((uintptr_t)impl)) return nullptr;
        uint8_t* arr = *reinterpret_cast<uint8_t**>(impl + 0x10);
        if (!IsValidPtr((uintptr_t)arr)) return nullptr;
        if (g_cfg.preset != 0) {
            uint32_t alt = idx;
            if (idx == 0xCu)      alt = 0xEu;  // DrawGroundNodesNear -> DrawGroundNodesBilinearNear
            else if (idx == 0xFu) alt = 0x11u; // DrawGroundNodesFar  -> DrawGroundNodesBilinearFar
            if (alt != idx) {
                uintptr_t psoPtr = *reinterpret_cast<uintptr_t*>(arr + static_cast<size_t>(alt) * 8u);
                if (IsValidPtr(psoPtr)) {
                    idx = alt;
                    g_groundBilinHits.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
        return arr + static_cast<size_t>(idx) * 8u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void* __fastcall hk_GroundGetPSO(uint8_t* impl, uint32_t idx) {
    return EvalGroundGetPsoSafe(impl, idx);
}

// =========================================================================
// Detour 4d: DeferredLighting::drawDeferredLight (RVA 0x049C0110)
// Verified @ 0x049C0168..0x049C02AF & 0x049C59AB: in outdoor scenes, active
// directional sunlight sets DeferredLighting+0x9F8 (UseSDSM) = 1, which
// bypasses FastShadow (+0xA10) and forces the massive 46KB 4-cascade
// DeferredLightSDSM compute shader (~2.5ms) even when Shadows=OFF!
// Temporarily clearing +0x9F8 to 0 (only when target Fast PSO is non-null)
// cleanly routes to DeferredLightFast with zero side effects!
// =========================================================================
static bool TryClearSdsmSafe(uint8_t* self, uint8_t a5, uint8_t a6, uint8_t a7, uint8_t& outSaved) {
    __try {
        if (!IsValidPtr((uintptr_t)self)) return false;
        uint8_t cur = self[0x9F8];
        if (cur == 0) return false;
        uint32_t fast = *reinterpret_cast<uint32_t*>(self + 0xA10);
        uintptr_t slotOff = 0;
        if (a5 != 0)      slotOff = fast ? (a7 ? 0x368u : 0x360u) : (a7 ? 0x590u : 0x588u);
        else if (a6 != 0) slotOff = fast ? (a7 ? 0x3F0u : 0x3D0u) : (a7 ? 0x3E0u : 0x3C0u);
        else              slotOff = fast ? (a7 ? 0x3A8u : 0x3A0u) : (a7 ? 0x580u : 0x578u);
        uintptr_t targetPso = *reinterpret_cast<uintptr_t*>(self + slotOff);
        if (!IsValidPtr(targetPso)) return false;
        outSaved = cur;
        self[0x9F8] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void RestoreSdsmSafe(uint8_t* self, uint8_t saved) {
    __try {
        if (IsValidPtr((uintptr_t)self)) self[0x9F8] = saved;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall hk_DeferredLightDraw(uint8_t* self, void* ctx, void* r8, void* r9,
                                     uintptr_t a5, uintptr_t a6, uintptr_t a7) {
    uint8_t saved = 0;
    bool patched = false;
    if (g_cfg.preset != 0 && g_cfg.shadows == ShadowMode::Off) {
        patched = TryClearSdsmSafe(self, static_cast<uint8_t>(a5 & 0xFFu),
                                   static_cast<uint8_t>(a6 & 0xFFu),
                                   static_cast<uint8_t>(a7 & 0xFFu), saved);
        if (patched) g_sdsmBypassHits.fetch_add(1, std::memory_order_relaxed);
    }
    if (g_origDeferredLightDraw) g_origDeferredLightDraw(self, ctx, r8, r9, a5, a6, a7);
    if (patched) RestoreSdsmSafe(self, saved);
}

// =========================================================================
// Detour 5: ShadowCast complete elimination for ShadowMode::Off
//   5a. ShadowCast::drawCasters (RVA 0x049C6A30): skips SST static shadow draws
//       and triggers RE8's built-in Reverse-Z ClearDepthStencilView(0.0f).
//   5b. ShadowCast::update (vtable 0x072E90B0 slot 15, RVA 0x049C88A0):
//       zeros mStrategy (+0x338/+0x33C) and clears dirty/dynamic bits in mFlags
//       (+0x314) so ALL 19 renderers (MeshRenderer, SpeedTree, Foliage, Ground,
//       SDFShadow, etc.) skip shadow draws & shadow culling dispatches 100%!
//   5c. ShadowCast::draw (vtable 0x072E90B0 slot 14, RVA 0x049C8310):
//       clears each active shadow RenderTarget* ONCE per shadowGen to 0.0f
//       (via original draw + hk_ShadowCastDraw returning 0, exiting before
//       CopyDepth), then skips all subsequent frames cleanly (0.00ms)!
// =========================================================================
uint8_t __fastcall hk_ShadowCastDraw(void* ctxPair, void* shadowTarget) {
    if (g_cfg.preset != 0 && g_cfg.shadows == ShadowMode::Off) {
        g_shadowDrawsSkipped.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    return g_origShadowCastDraw ? g_origShadowCastDraw(ctxPair, shadowTarget) : 0;
}

static bool IsShadowRtCleared(void* rt, uint32_t gen) {
    std::lock_guard<std::mutex> lk(g_shadowRtMutex);
    if (g_clearedShadowGen != gen) {
        g_clearedShadowGen = gen;
        g_clearedShadowRtCount.store(0, std::memory_order_relaxed);
        return false;
    }
    size_t n = g_clearedShadowRtCount.load(std::memory_order_relaxed);
    for (size_t i = 0; i < n; ++i) {
        if (g_clearedShadowRts[i] == rt) return true;
    }
    return false;
}

static void MarkShadowRtCleared(void* rt, uint32_t gen) {
    std::lock_guard<std::mutex> lk(g_shadowRtMutex);
    if (g_clearedShadowGen != gen) {
        g_clearedShadowGen = gen;
        g_clearedShadowRtCount.store(0, std::memory_order_relaxed);
    }
    size_t n = g_clearedShadowRtCount.load(std::memory_order_relaxed);
    for (size_t i = 0; i < n; ++i) {
        if (g_clearedShadowRts[i] == rt) return;
    }
    if (n < kMaxClearedShadowRts) {
        g_clearedShadowRts[n] = rt;
        g_clearedShadowRtCount.store(n + 1, std::memory_order_relaxed);
    }
}

static void ResetClearedShadowRtsIfNeeded() {
    if (g_clearedShadowRtCount.load(std::memory_order_relaxed) == 0) return;
    std::lock_guard<std::mutex> lk(g_shadowRtMutex);
    g_clearedShadowRtCount.store(0, std::memory_order_relaxed);
}

struct ShadowCastProbe {
    uint8_t* shadowPtr = nullptr;
    void* activeRt = nullptr;
    uint32_t shadowGen = 0;
    bool valid = false;
};

static ShadowCastProbe ProbeShadowCastSafe(void* self) {
    ShadowCastProbe p;
    __try {
        if (!IsValidPtr((uintptr_t)self)) return p;
        uint8_t* s = reinterpret_cast<uint8_t*>(self);
        uint8_t* mShadow = *reinterpret_cast<uint8_t**>(s + 0x88);
        int32_t cacheIdx = *reinterpret_cast<int32_t*>(s + 0x320);
        if (!IsValidPtr((uintptr_t)mShadow) || cacheIdx == -1) return p;
        uint32_t subres = *reinterpret_cast<uint32_t*>(s + 0x310);
        if (subres >= 16u) return p;
        void* rt = *reinterpret_cast<void**>(mShadow + 0xE0 + static_cast<size_t>(subres) * 8);
        if (!IsValidPtr((uintptr_t)rt)) return p;
        uint8_t* sm = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_SHADOW_MGR);
        uint32_t gen = 0;
        if (IsValidPtr((uintptr_t)sm)) {
            gen = *reinterpret_cast<uint32_t*>(sm + 0x2A4C) + *reinterpret_cast<uint32_t*>(sm + 0x2A50);
        }
        p.shadowPtr = mShadow;
        p.activeRt = rt;
        p.shadowGen = gen;
        p.valid = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        p.valid = false;
    }
    return p;
}

static bool ClearShadowCastOnceSafe(void* self, void* ctx) {
    __try {
        uint8_t* s = reinterpret_cast<uint8_t*>(self);
        uint32_t* pFlags = reinterpret_cast<uint32_t*>(s + 0x314);
        uint32_t saved = *pFlags;
        // CacheEnable=0, CacheDirty=1, DynShadow=0, DrawDynShadow=0 -> binds active RT,
        // calls hk_ShadowCastDraw (returns 0), executes ClearDepthStencilView(0.0f),
        // exits before CopyDepth & clears mShadow+0x13=0.
        *pFlags = (saved & ~0x3003u) | 2u;
        if (g_origShadowCastLayerDraw) g_origShadowCastLayerDraw(self, ctx);
        *pFlags = (saved & ~0x3002u) | 1u;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

static void ClearShadowDirtyFlagSafe(uint8_t* mShadow) {
    __try {
        if (IsValidPtr((uintptr_t)mShadow)) {
            mShadow[0x13] = 0;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static void SuppressShadowCastFlagsSafe(void* self) {
    __try {
        if (!IsValidPtr((uintptr_t)self)) return;
        uint8_t* s = reinterpret_cast<uint8_t*>(self);
        uint8_t* mShadow = *reinterpret_cast<uint8_t**>(s + 0x88);
        if (!IsValidPtr((uintptr_t)mShadow)) return;
        // Zero strategy (+0x338) & prevStrategy (+0x33C for clean re-bake if shadows re-enabled)
        // and force CacheEnable=1, CacheDirty=0, DynShadow=0, DrawDynShadow=0 in mFlags (+0x314).
        *reinterpret_cast<uint32_t*>(s + 0x338) = 0u;
        *reinterpret_cast<uint32_t*>(s + 0x33C) = 0u;
        uint32_t* pFlags = reinterpret_cast<uint32_t*>(s + 0x314);
        *pFlags = (*pFlags & ~0x3002u) | 1u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall hk_ShadowCastLayerUpdate(void* self) {
    if (g_origShadowCastLayerUpd) g_origShadowCastLayerUpd(self);
    if (g_cfg.preset != 0 && g_cfg.shadows == ShadowMode::Off) {
        SuppressShadowCastFlagsSafe(self);
    }
}

void __fastcall hk_ShadowCastLayerDraw(void* self, void* ctx) {
    if (g_cfg.preset != 0 && g_cfg.shadows == ShadowMode::Off) {
        ShadowCastProbe p = ProbeShadowCastSafe(self);
        if (!p.valid) return;
        if (IsShadowRtCleared(p.activeRt, p.shadowGen)) {
            ClearShadowDirtyFlagSafe(p.shadowPtr);
            g_shadowLayerSkips.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (ClearShadowCastOnceSafe(self, ctx)) {
            MarkShadowRtCleared(p.activeRt, p.shadowGen);
        }
        return;
    }
    ResetClearedShadowRtsIfNeeded();
    if (g_origShadowCastLayerDraw) g_origShadowCastLayerDraw(self, ctx);
}

// =========================================================================
// Detour 5b & 5c: GeometryAO complete elimination (RVA 0x049B23A0 & 0x04AD64A0)
// RenderConfig::AOSetting=NONE only disables SSAO, leaving full-screen
// GeometryAO compute passes (ApplyGeometryAO_Directional/Sphere) AND heavy
// CombineLightingGAO / IndirectIlluminationWithGAO shaders active!
// All 9 callers of getGeometryAOController null-check rax cleanly!
// =========================================================================
void __fastcall hk_ApplyGeometryAO(void* a1, void* a2, void* a3, void* a4, void* a5, uint32_t a6, uint32_t a7, void* a8) {
    if (g_cfg.preset != 0 && g_cfg.disableAO) {
        g_gaoSkips.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (g_origApplyGeomAO) g_origApplyGeomAO(a1, a2, a3, a4, a5, a6, a7, a8);
}

static void* CallOrigGetGaoCtrlSafe(void* scene) {
    __try {
        void* typeInfo = *reinterpret_cast<void**>(g_re8Base + RVA_TYPEINFO_GAO_CTRL);
        auto fnFind = reinterpret_cast<FnFindSceneComp>(g_re8Base + RVA_FN_FIND_SCENE_COMPONENT);
        void** pp = fnFind(typeInfo, scene);
        return IsValidPtr((uintptr_t)pp) ? *pp : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

void* __fastcall hk_GetGeometryAOController(void* /*mgr*/, void* scene) {
    if (g_cfg.preset != 0 && g_cfg.disableAO) {
        g_gaoSkips.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    return CallOrigGetGaoCtrlSafe(scene);
}

// =========================================================================
// Detour 6: CubemapRecapture & CubemapLightingReFilter vtable hooks
// Verified vtables: CubemapRecapture=0x072EA088 (slot 15 = 0x049D5620)
// and CubemapLightingReFilter=0x072EA008 (slot 14 = 0x049D3450).
// Uses RE8's built-in completion self-detach path (detachChildLayer) so
// 6-face real-time cubemap recaptures are skipped with zero leaked layers!
// =========================================================================
static bool DetachCubemapRecaptureSafe(void* self) {
    __try {
        if (!IsValidPtr((uintptr_t)self)) return false;
        uint8_t* s = reinterpret_cast<uint8_t*>(self);
        if (!IsValidPtr(*reinterpret_cast<uintptr_t*>(s + 0x40))) return false;
        *reinterpret_cast<uint32_t*>(s + 0x98) = *reinterpret_cast<uint32_t*>(s + 0x88);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void __fastcall hk_CubemapRecaptureUpdate(void* self) {
    if (g_cfg.preset != 0 && g_cfg.disableCubemapRecapture) {
        g_cubemapSkips.fetch_add(1, std::memory_order_relaxed);
        if (DetachCubemapRecaptureSafe(self) && g_origCubemapRecaptureUpd) {
            g_origCubemapRecaptureUpd(self);
        }
        return;
    }
    if (g_origCubemapRecaptureUpd) g_origCubemapRecaptureUpd(self);
}

static bool DetachCubemapReFilterSafe(void* self) {
    __try {
        if (!IsValidPtr((uintptr_t)self)) return false;
        uint8_t* s = reinterpret_cast<uint8_t*>(self);
        if (!IsValidPtr(*reinterpret_cast<uintptr_t*>(s + 0x40))) return false;
        *reinterpret_cast<uint32_t*>(s + 0x1B0) = *reinterpret_cast<uint32_t*>(s + 0x1B8);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void __fastcall hk_CubemapReFilterDraw(void* self, void* ctx) {
    if (g_cfg.preset != 0 && g_cfg.disableCubemapRecapture) {
        g_cubemapSkips.fetch_add(1, std::memory_order_relaxed);
        if (DetachCubemapReFilterSafe(self) && g_origCubemapReFilterDraw) {
            g_origCubemapReFilterDraw(self, ctx);
        }
        return;
    }
    if (g_origCubemapReFilterDraw) g_origCubemapReFilterDraw(self, ctx);
}

// =========================================================================
// Detour 7: Smart World-Size + Skinned-Actor Tiered Culler (RVA 0x04A97640)
// Single caller (0x04A7BBBA inside 0x04A7B520).
// Also skips dead ShadowCast views (viewIdx >= viewArray[0xC739]) when
// ShadowMode::Off! Leaving shadow visibility bits at 0 both eliminates dead
// shadow CPU culling AND lets MeshRenderer (0x04AA4F26) skip GPU skinning on
// behind-camera skinned actors/crowds!
// Main-camera tiers (smoothly adapted by g_gpuPressure in [0..1]):
// - Tier 0 (Skinned Characters/Enemies/NPCs >= 0.7m): NEVER SmallObjCulled!
//   Tiny ambient skinned critters (<0.7m) cull gently far away.
// - Tier 1 (True Landmarks & Major Occluders >= 3.5m / any mesh >= 7.5m):
//   0.55x..0.90x (1.1x..1.8x vanilla 1080p range -> buildings never pop out!)
// - Tier 2 (Mid-Large World Objects 2.2-7.5m: fences, roofs, bushes, carts, rocks):
//   1.35x..2.50x (fixes previous 0.35x over-retention across huge open areas!)
// - Tier 3 (Medium Props 1.0-2.2m): 2.20x..4.00x
// - Tier 4 (Small/Tiny Clutter <1.0m): 5.0x..12.5x
// Lock-free & thread-local stack mutation only -> ~15ns/mesh across 6 workers.
// =========================================================================
struct SmartCullResult {
    bool  applied = false;
    bool  skipShadowView = false;
    bool  metaResolved = false;
    int   tier = -1;       // 0=skinned, 1=landmark/big-occluder, 2=mid-large, 3=med-prop, 4=small/tiny
    int   skipReason = 0;  // 0=applied, 1=viewMaskOff, 2=origScaleZero, 3=invalidOrSeh, 4=shadowViewSkipped
    float origScale = 0.0f;
    float newScale = 0.0f;
    float sceneThresh = 0.0f;
};

static SmartCullResult ComputeSmartCullScaleSafe(MeshCullCtx* ctx, uint32_t idx) {
    SmartCullResult res;
    __try {
        if (!IsValidPtr((uintptr_t)ctx) || idx >= 16u) { res.skipReason = 3; return res; }
        if (!IsValidPtr((uintptr_t)ctx->ppMeshFlags) || !IsValidPtr((uintptr_t)ctx->pViewData) ||
            !IsValidPtr((uintptr_t)ctx->pWorldAabbs) || !IsValidPtr((uintptr_t)ctx->pMeshCullScale)) {
            res.skipReason = 3;
            return res;
        }

        const uint8_t* frameRbp = reinterpret_cast<const uint8_t*>(ctx) - 0x68;
        bool frameLayoutOk =
            (ctx->ppMeshFlags == reinterpret_cast<const uint8_t* const*>(frameRbp + 0x40)) &&
            (ctx->pMeshCullScale == reinterpret_cast<float*>(const_cast<uint8_t*>(frameRbp + 0xF0)));

        // When ShadowMode::Off, skip dead ShadowCast views (viewIdx >= viewArray[0xC739])!
        // Verified @ 0x04A7B5E0 ([rbp+0x30] = viewArray), 0x04AA0EAD (viewArray[0xC739] = numMainViews),
        // and 0x04AA4F26 (leaving shadow vis bits 0 enables off-screen behind-camera skinning culling!).
        if (frameLayoutOk && g_cfg.shadows == ShadowMode::Off && IsValidPtr((uintptr_t)ctx->pViewIdx)) {
            const uint8_t* viewArray = *reinterpret_cast<const uint8_t* const*>(frameRbp + 0x30);
            if (IsValidPtr((uintptr_t)viewArray)) {
                uint32_t numMainViews = static_cast<uint32_t>(viewArray[0xC739]);
                uint32_t viewIdx = *ctx->pViewIdx;
                if (numMainViews > 0u && viewIdx >= numMainViews) {
                    res.skipShadowView = true;
                    res.skipReason = 4;
                    return res;
                }
            }
        }

        const uint8_t* flagsBatch = *ctx->ppMeshFlags;
        if (!IsValidPtr((uintptr_t)flagsBatch)) { res.skipReason = 3; return res; }
        if ((flagsBatch[idx] & ctx->pViewData[0xA4]) == 0) { res.skipReason = 1; return res; }

        if (IsValidPtr((uintptr_t)ctx->pSceneThresh)) {
            res.sceneThresh = *ctx->pSceneThresh;
        }
        float origScale = ctx->pMeshCullScale[idx];
        res.origScale = origScale;
        // Respect Capcom's explicit never-cull meshes (SmallObjectCullingFactor == 0.0f)
        if (origScale <= 0.0001f) { res.skipReason = 2; return res; }

        bool isSkinned = false;
        bool isOccluder = false;
        if (frameLayoutOk) {
            const uint8_t* const* ppFlagsBase = *reinterpret_cast<const uint8_t* const* const*>(frameRbp + 0x60);
            const uint8_t* const* ppEntries   = *reinterpret_cast<const uint8_t* const* const*>(frameRbp + 0x10);
            const uint8_t* const* const* ppMeshTable = *reinterpret_cast<const uint8_t* const* const* const*>(frameRbp + 0x38);
            if (IsValidPtr((uintptr_t)ppFlagsBase) && IsValidPtr((uintptr_t)ppEntries) && IsValidPtr((uintptr_t)ppMeshTable)) {
                const uint8_t* flagsBase = *ppFlagsBase;
                const uint8_t* entries   = *ppEntries;
                const uint8_t* const* meshTable = *ppMeshTable;
                if (IsValidPtr((uintptr_t)flagsBase) && IsValidPtr((uintptr_t)entries) && IsValidPtr((uintptr_t)meshTable) &&
                    flagsBatch >= flagsBase) {
                    size_t slot = static_cast<size_t>(flagsBatch - flagsBase) + static_cast<size_t>(idx);
                    if (slot < 65536u) {
                        uint16_t meshId = *reinterpret_cast<const uint16_t*>(entries + slot * 32u + 0x0C);
                        const uint8_t* meshEntry = meshTable[meshId];
                        if (IsValidPtr((uintptr_t)meshEntry)) {
                            const uint8_t* mesh = *reinterpret_cast<const uint8_t* const*>(meshEntry + 0x40);
                            if (IsValidPtr((uintptr_t)mesh)) {
                                res.metaResolved = true;
                                // Mesh::isOccluder (0x00E0EFD0): (mesh+0x388 >> 16) & 1
                                isOccluder = ((*reinterpret_cast<const uint32_t*>(mesh + 0x388) >> 16) & 1u) != 0;
                                // Mesh::isSkinningMesh (0x049F92D0): mesh[0x12F] && ((*(mesh+0x278)->+0xC8)->+0x10 & 1)
                                if (mesh[0x12F] != 0) {
                                    const uint8_t* resPtr = *reinterpret_cast<const uint8_t* const*>(mesh + 0x278);
                                    if (IsValidPtr((uintptr_t)resPtr)) {
                                        const uint8_t* hdr = *reinterpret_cast<const uint8_t* const*>(resPtr + 0xC8);
                                        if (IsValidPtr((uintptr_t)hdr) && ((hdr[0x10] & 1u) != 0)) {
                                            isSkinned = true;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        const float* bb = ctx->pWorldAabbs + static_cast<size_t>(idx) * 8u;
        float dx = bb[4] - bb[0]; if (dx < 0.0f) dx = -dx;
        float dy = bb[5] - bb[1]; if (dy < 0.0f) dy = -dy;
        float dz = bb[6] - bb[2]; if (dz < 0.0f) dz = -dz;
        float maxDim = (dx > dy) ? ((dx > dz) ? dx : dz) : ((dy > dz) ? dy : dz);
        if (maxDim <= 0.001f || maxDim > 5000.0f) { res.skipReason = 3; return res; }

        float p = g_gpuPressure.load(std::memory_order_relaxed);
        if (p < 0.0f) p = 0.0f;
        if (p > 1.0f) p = 1.0f;

        float newScale = origScale;
        int tier = 2;
        // Note: MeshSmallObjCull (0x04A97803) compares NDC span in [-1..+1] (screen width = 2.0!)
        // against sceneThresh (~0.0148) * newScale. Scale tiers smoothly with g_gpuPressure [0..1]
        // so normal 30 FPS scenes stay untouched while heavy open areas trim distant background clutter!
        if (isSkinned) {
            tier = 0;
            if (maxDim >= 0.70f) {
                // Human/enemy/weapon-sized skinned actors: NEVER SmallObjCulled!
                newScale = 0.0f;
            } else {
                // Tiny ambient skinned critters/trinkets (<0.7m): visible near/mid, cull far specks
                float cap = (origScale < 1.0f) ? origScale : 1.0f;
                newScale = cap * (1.50f + 3.50f * p);
            }
        } else if ((isOccluder && maxDim >= 6.00f) || maxDim >= 10.00f) {
            // True landmarks, buildings, cliffs, giant trees & major occluders (<=1.6% screen @ p=1 -> ~350-500m+ draw distance!)
            tier = 1;
            float cap = (origScale < 1.0f) ? origScale : 1.0f;
            newScale = cap * (0.60f + 1.50f * p);
        } else if (maxDim >= 4.50f) {
            // Large structures/roofs/trees/mid-occluders (4.5-10.0m): ~80m+ draw distance even at p=1
            tier = 2;
            float cap = (origScale < 1.25f) ? origScale : 1.25f;
            newScale = cap * (1.30f + 5.20f * p);
        } else if (maxDim >= 2.20f) {
            // Mid-size world props (2.2-4.5m): bushes, fences, snow mounds, carts, rocks (~28m+ @ p=1, trims heavy open-area clutter)
            tier = 2;
            float cap = (origScale < 1.25f) ? origScale : 1.25f;
            newScale = cap * (1.80f + 9.20f * p);
        } else if (maxDim >= 1.00f) {
            // Medium props (1.0-2.2m): crates, barrels, doors, shrubs, signs
            tier = 3;
            float base = (origScale > 1.0f) ? origScale : 1.0f;
            newScale = base * (2.80f + 8.70f * p);
        } else {
            // Small/tiny clutter (<1.0m): debris, trim, grass clumps, pebbles
            tier = 4;
            float base = (origScale > 1.0f) ? origScale : 1.0f;
            newScale = (maxDim >= 0.50f) ? (base * (6.00f + 9.00f * p)) : (base * (10.0f + 12.0f * p));
        }

        res.applied  = true;
        res.tier     = tier;
        res.newScale = newScale;
        return res;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        res.applied = false;
        res.skipReason = 3;
        return res;
    }
}

static bool ReadOutVisBitSafe(MeshCullCtx* ctx, uint32_t idx) {
    __try {
        if (!IsValidPtr((uintptr_t)ctx) || !IsValidPtr((uintptr_t)ctx->ppOutVisMasks) || !IsValidPtr((uintptr_t)ctx->pViewIdx))
            return true;
        const uint64_t* masks = *ctx->ppOutVisMasks;
        if (!IsValidPtr((uintptr_t)masks)) return true;
        uint32_t v = *ctx->pViewIdx;
        return ((masks[v] >> idx) & 1ULL) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return true;
    }
}

void __fastcall hk_MeshSmallObjCull(MeshCullCtx* ctx, uint32_t idx) {
    bool diag = g_cullDiagCapture.load(std::memory_order_relaxed);
    if (g_cfg.preset != 0 && g_cfg.smartWorldCull && g_origMeshSmallObjCull) {
        SmartCullResult r = ComputeSmartCullScaleSafe(ctx, idx);
        if (r.skipShadowView) {
            if (diag) g_cullDiag.skipShadowView.fetch_add(1, std::memory_order_relaxed);
            return; // Leave shadow vis bit 0!
        }
        if (r.applied) {
            ctx->pMeshCullScale[idx] = r.newScale;
            g_origMeshSmallObjCull(ctx, idx);
            ctx->pMeshCullScale[idx] = r.origScale;
            if (diag) {
                g_cullDiag.calls.fetch_add(1, std::memory_order_relaxed);
                g_cullDiag.ok.fetch_add(1, std::memory_order_relaxed);
                if (r.metaResolved) g_cullDiag.metaOk.fetch_add(1, std::memory_order_relaxed);
                else                g_cullDiag.metaFail.fetch_add(1, std::memory_order_relaxed);
                if (r.tier >= 0 && r.tier < 5) {
                    g_cullDiag.tierCount[r.tier].fetch_add(1, std::memory_order_relaxed);
                    if (!ReadOutVisBitSafe(ctx, idx)) {
                        g_cullDiag.tierCulled[r.tier].fetch_add(1, std::memory_order_relaxed);
                        g_cullDiag.totalCulled.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                AtomicMinFloat(g_cullDiag.minThreshBits, r.sceneThresh);
                AtomicMaxFloat(g_cullDiag.maxThreshBits, r.sceneThresh);
                AtomicMinFloat(g_cullDiag.minScaleBits, r.origScale);
                AtomicMaxFloat(g_cullDiag.maxScaleBits, r.origScale);
            }
            return;
        }
        if (diag) {
            g_cullDiag.calls.fetch_add(1, std::memory_order_relaxed);
            if (r.skipReason == 1)      g_cullDiag.skipMask.fetch_add(1, std::memory_order_relaxed);
            else if (r.skipReason == 2) g_cullDiag.skipZero.fetch_add(1, std::memory_order_relaxed);
            else                        g_cullDiag.failOrSeh.fetch_add(1, std::memory_order_relaxed);
        }
    } else if (diag) {
        g_cullDiag.calls.fetch_add(1, std::memory_order_relaxed);
    }
    if (g_origMeshSmallObjCull) g_origMeshSmallObjCull(ctx, idx);
}

// =========================================================================
// Detour 8: Geometry-Verified, GPU-Adaptive Safe Smart LOD Booster (RVA 0x049F6F40)
// Single caller (0x04A9BC32 inside MeshRenderer::render).
// Inspects RE Engine's exact .mesh LOD submesh table (verified @ 0x04A04590..0x04A045C4:
// lodHdr+0x38 -> lodGroup[lod] -> numGroups & group[1] & submesh indexCount at +0x14)
// to verify which LODs contain real geometry! Unlocks safe promotion on 2-LOD and
// 3-LOD meshes (previously 97.7% skipped!) while NEVER entering empty/stripped last LODs!
// =========================================================================
static uint32_t GetMeshLodIndexCount(const uint8_t* lodHdr, uint8_t lodIdx) {
    const uint8_t* const* lodGroupPtrs = *reinterpret_cast<const uint8_t* const* const*>(lodHdr + 0x38);
    if (!IsValidPtr((uintptr_t)lodGroupPtrs)) return 0u;
    const uint8_t* lodGroup = lodGroupPtrs[lodIdx];
    if (!IsValidPtr((uintptr_t)lodGroup)) return 0u;
    uint8_t numGroups = lodGroup[0];
    if (numGroups == 0u || numGroups > 64u) return 0u;
    const uint8_t* const* groupPtrs = *reinterpret_cast<const uint8_t* const* const*>(lodGroup + 8);
    if (!IsValidPtr((uintptr_t)groupPtrs)) return 0u;

    uint32_t totalIndices = 0u;
    for (uint8_t g = 0; g < numGroups; ++g) {
        const uint8_t* grp = groupPtrs[g];
        if (!IsValidPtr((uintptr_t)grp)) continue;
        uint8_t numSub = grp[1];
        if (numSub > 64u) numSub = 64u;
        for (uint8_t s = 0; s < numSub; ++s) {
            totalIndices += *reinterpret_cast<const uint32_t*>(grp + static_cast<size_t>(s) * 24u + 0x14u);
        }
    }
    return totalIndices;
}

// Returns adjusted LOD and sets outReason:
// 0=promoted, 1=1L(numLods<2), 2=fx(override/FixedLod), 3=mx(base>=maxValid),
// 4=em(maxValid==0), 5=s0(kept at baseLod), 6=er(invalid/SEH)
static uint8_t AdjustSafeSmartLodSafe(const uint8_t* mesh, const float* center, const void* viewLodData, uint8_t baseLod, int& outReason) {
    outReason = 6;
    __try {
        if (!IsValidPtr((uintptr_t)mesh)) return baseLod;
        // Respect explicit overrideLod (+0xC4 != 0xFF) and FixedLod mode (+0x2E4 == 1)
        if (mesh[0xC4] != 0xFFu) { outReason = 2; return baseLod; }
        if (*reinterpret_cast<const uint32_t*>(mesh + 0x2E4) == 1u) { outReason = 2; return baseLod; }

        const uint8_t* resPtr = *reinterpret_cast<const uint8_t* const*>(mesh + 0x278);
        if (!IsValidPtr((uintptr_t)resPtr)) return baseLod;
        const uint8_t* hdr = *reinterpret_cast<const uint8_t* const*>(resPtr + 0xC8);
        if (!IsValidPtr((uintptr_t)hdr)) return baseLod;
        const uint8_t* lodHdr = *reinterpret_cast<const uint8_t* const*>(hdr + 0x18);
        if (!IsValidPtr((uintptr_t)lodHdr)) return baseLod;

        uint8_t numLods = lodHdr[0];
        if (numLods < 2u || numLods > 16u) { outReason = 1; return baseLod; }

        bool isSkinned = (mesh[0x12F] != 0) && ((hdr[0x10] & 1u) != 0);

        // Determine highest verified non-empty LOD!
        // For the very last LOD (numLods-1), require >=36 indices (12 tris) AND >=2.5% of LOD0
        // triangle count so stripped/billboard/empty sentinel last LODs are automatically avoided!
        uint8_t maxValidLod = (numLods >= 3u) ? static_cast<uint8_t>(numLods - 2u) : 0u;
        if (!isSkinned) {
            uint32_t lod0Idx = GetMeshLodIndexCount(lodHdr, 0u);
            for (int cand = static_cast<int>(numLods) - 1; cand >= 1; --cand) {
                uint32_t cIdx = GetMeshLodIndexCount(lodHdr, static_cast<uint8_t>(cand));
                bool ok = (cand < static_cast<int>(numLods) - 1)
                    ? (cIdx >= 12u)
                    : (cIdx >= 36u && (lod0Idx == 0u || static_cast<uint64_t>(cIdx) * 40ULL >= static_cast<uint64_t>(lod0Idx)));
                if (ok) {
                    maxValidLod = static_cast<uint8_t>(cand);
                    break;
                }
            }
        } else {
            // Keep skinned actors/enemies strictly <= numLods - 2 (never ultra-coarse distant silhouette!)
            maxValidLod = (numLods >= 3u) ? static_cast<uint8_t>(numLods - 2u) : 0u;
        }
        if (maxValidLod == 0u) { outReason = 4; return baseLod; }
        if (baseLod >= maxValidLod) { outReason = 3; return baseLod; }

        float p = g_gpuPressure.load(std::memory_order_relaxed);
        if (p < 0.0f) p = 0.0f;
        if (p > 1.0f) p = 1.0f;

        // Evaluate RE8's native LOD metric (verified @ 0x049D6C10) vs threshold[0]
        bool pastHalfLod0 = false;
        bool pastMidActor = false;
        if (IsValidPtr((uintptr_t)center) && IsValidPtr((uintptr_t)viewLodData)) {
            const float* v = reinterpret_cast<const float*>(viewLodData);
            const float* meshLod = reinterpret_cast<const float*>(mesh + 0x320);
            int32_t lodCnt = *reinterpret_cast<const int32_t*>(mesh + 0x324);
            if (lodCnt >= 2 && lodCnt <= 16) {
                float d = (center[0] * v[0] + center[1] * v[1] + center[2] * v[2]) * v[4] + v[5];
                float metric = d * meshLod[0] + v[6] * meshLod[2];
                float th0 = meshLod[3]; // threshold[0] at mesh+0x32C
                if (th0 > 0.0001f && metric > 0.0f) {
                    pastHalfLod0 = (metric > th0 * (0.60f - 0.30f * p));
                    pastMidActor = (metric > th0 * (0.70f - 0.30f * p));
                }
            }
        }

        uint32_t outLod = baseLod;
        if (isSkinned) {
            if (baseLod >= 1u) {
                outLod = baseLod + ((p >= 0.40f) ? 2u : 1u);
            } else if (pastMidActor && p >= 0.15f) {
                // Mid/far crowd actor under load -> safe LOD1 (close-up faces stay LOD0!)
                outLod = 1u;
            }
        } else {
            if (baseLod >= 1u) {
                outLod = (p >= 0.25f) ? maxValidLod : (baseLod + 2u);
            } else if (pastHalfLod0 && p >= 0.65f) {
                outLod = maxValidLod;
            } else if (pastHalfLod0 && p >= 0.20f) {
                outLod = baseLod + 2u;
            } else if (numLods >= 3u || pastHalfLod0 || p >= 0.35f) {
                outLod = baseLod + 1u;
            }
        }

        if (outLod > maxValidLod) outLod = maxValidLod;
        outReason = (outLod > baseLod) ? 0 : 5;
        return static_cast<uint8_t>(outLod);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outReason = 6;
        return baseLod;
    }
}

uint8_t __fastcall hk_MeshCalcBaseLod(const uint8_t* mesh, const float* center, const void* viewLodData) {
    uint8_t baseLod = g_origMeshCalcBaseLod ? g_origMeshCalcBaseLod(mesh, center, viewLodData) : 0u;
    if (g_cfg.preset != 0 && g_cfg.smartWorldCull) {
        int vd = g_visDiagMode.load(std::memory_order_relaxed);
        if (vd != 3 && vd != 5) {
            int reason = 6;
            uint8_t adj = AdjustSafeSmartLodSafe(mesh, center, viewLodData, baseLod, reason);
            if (g_cullDiagCapture.load(std::memory_order_relaxed)) {
                g_cullDiag.lodCalls.fetch_add(1, std::memory_order_relaxed);
                if (adj > baseLod) {
                    g_cullDiag.lodPromoted.fetch_add(1, std::memory_order_relaxed);
                } else {
                    switch (reason) {
                        case 1: g_cullDiag.lod1L.fetch_add(1, std::memory_order_relaxed); break;
                        case 2: g_cullDiag.lodFx.fetch_add(1, std::memory_order_relaxed); break;
                        case 3: g_cullDiag.lodMx.fetch_add(1, std::memory_order_relaxed); break;
                        case 4: g_cullDiag.lodEm.fetch_add(1, std::memory_order_relaxed); break;
                        case 5: g_cullDiag.lodS0.fetch_add(1, std::memory_order_relaxed); break;
                        default: g_cullDiag.lodEr.fetch_add(1, std::memory_order_relaxed); break;
                    }
                }
            }
            return adj;
        }
    }
    return baseLod;
}

static float g_lastAppliedLodRate = -1.0f;

static void SetMeshLodRateWithRefreshSafe(uint8_t* meshMgr, float newRate) {
    if (!IsValidPtr((uintptr_t)meshMgr) || newRate <= 0.05f) return;
    float* pRate = reinterpret_cast<float*>(meshMgr + 0x38);
    bool valueChanged = (g_lastAppliedLodRate < 0.0f) || (std::fabs(g_lastAppliedLodRate - newRate) > 0.005f);
    *pRate = newRate;
    if (valueChanged) {
        g_lastAppliedLodRate = newRate;
        // Command 1 on MeshMgr+0x1151E8 rebuilds every loaded mesh's LOD distance table (0x04AA0AE8)!
        auto fnEnqueue = reinterpret_cast<FnMeshQueueEnqueue>(g_re8Base + RVA_FN_MESH_QUEUE_ENQUEUE);
        uint32_t cmd = 1u;
        fnEnqueue(meshMgr + 0x1151E8, &cmd);
    }
}

static bool PatchStaticVTableSlot(uintptr_t vtableAddr, size_t slotIdx, uintptr_t expectedTarget, void* hookFn, void** outOrig) {
    void** vt = reinterpret_cast<void**>(vtableAddr);
    if (reinterpret_cast<uintptr_t>(vt[slotIdx]) != expectedTarget) {
        LogWarn("StaticVTable mismatch @ %p[%zu]: expected %p got %p",
            vt, slotIdx, reinterpret_cast<void*>(expectedTarget), vt[slotIdx]);
        return false;
    }
    DWORD oldProt = 0;
    if (!VirtualProtect(&vt[slotIdx], sizeof(void*), PAGE_READWRITE, &oldProt)) return false;
    if (outOrig) *outOrig = vt[slotIdx];
    vt[slotIdx] = hookFn;
    VirtualProtect(&vt[slotIdx], sizeof(void*), oldProt, &oldProt);
    return true;
}

// =========================================================================
// SEH-protected Renderer & RenderConfig accessors
// =========================================================================
static void CaptureVanillaSafe(uint8_t* r, uint8_t* rc) {
    __try {
        g_vanilla.imageQualityRate   = *reinterpret_cast<float*>(r + OFF_R_IMAGE_QUALITY_RATE);
        g_vanilla.shadowCacheEn      = r[OFF_R_SHADOW_CACHE_EN];
        g_vanilla.sstCullEn          = r[OFF_R_SST_CULL_EN];
        g_vanilla.dynamicShadow      = r[OFF_R_DYNAMIC_SHADOW_EN];
        uint8_t* meshMgr = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_MESH_MGR);
        if (IsValidPtr((uintptr_t)meshMgr)) {
            g_vanilla.meshCpuCullEn            = meshMgr[0x1D];
            g_vanilla.meshZPrepassDis          = meshMgr[0x23];
            g_vanilla.meshGpuShadowCull        = meshMgr[0x26];
            g_vanilla.meshGpuShadowNonSkinCull = meshMgr[0x27];
            g_vanilla.meshLodBias              = *reinterpret_cast<int32_t*>(meshMgr + 0x34);
            g_vanilla.meshLodScale             = *reinterpret_cast<float*>(meshMgr + 0x38);
        }
        uint8_t* shadowMgr = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_SHADOW_MGR);
        if (IsValidPtr((uintptr_t)shadowMgr)) {
            g_vanilla.maxDynShadowUpdate = *reinterpret_cast<uint32_t*>(shadowMgr + 0x2A60);
            g_vanilla.fwdLightingLevel   = *reinterpret_cast<int32_t*>(shadowMgr + 0x2A84);
            g_vanilla.shadowPrecision    = *reinterpret_cast<int32_t*>(shadowMgr + 0xA8);
            g_vanilla.lightCullingRes    = *reinterpret_cast<int32_t*>(shadowMgr + 0xAC);
            g_vanilla.vfxDepthOcclusion  = shadowMgr[0x2A80];
            float ers = *reinterpret_cast<float*>(shadowMgr + 0x2A54);
            g_vanilla.lightEffectiveRangeScale = (ers > 0.1f && ers <= 10.0f) ? ers : 1.0f;
        }
        uint8_t* stMgr = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_SPEEDTREE_MGR);
        if (IsValidPtr((uintptr_t)stMgr)) {
            uint8_t* stImpl = *reinterpret_cast<uint8_t**>(stMgr + 8);
            if (IsValidPtr((uintptr_t)stImpl)) {
                g_vanilla.speedTreeWind = stImpl[0x11C];
                g_vanilla.speedTreeGust = stImpl[0x11D];
                g_vanilla.speedTreeCaptured = true;
            }
        }
        uint8_t* primMgr = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_PRIMITIVE_MGR);
        if (IsValidPtr((uintptr_t)primMgr)) {
            g_vanilla.primDisableAllShadow = primMgr[0x23E4];
            g_vanilla.primParticleLightRes = *reinterpret_cast<int32_t*>(primMgr + 0x3834);
        }
        g_vanilla.smallObjCullEn     = r[OFF_R_SMALL_CULL_EN];
        g_vanilla.smallObjCullRatio  = *reinterpret_cast<float*>(r + OFF_R_SMALL_CULL_RATIO);
        g_vanilla.defaultShadowLodBias = *reinterpret_cast<float*>(r + OFF_R_SHADOW_LOD_BIAS);
        g_vanilla.texBias            = *reinterpret_cast<int32_t*>(r + OFF_R_TEX_BIAS);
        g_vanilla.texCutBias         = *reinterpret_cast<int32_t*>(r + OFF_R_TEX_CUT_BIAS);
        g_vanilla.swingEn            = r[OFF_R_SWING_EN];
        g_vanilla.swingUpdate        = r[OFF_R_SWING_UPDATE];
        g_vanilla.swingOnShadow      = r[OFF_R_SWING_ON_SHADOW_EN];
        g_vanilla.userVsOnShadow     = r[OFF_R_USER_VS_ON_SHADOW_EN];
        g_vanilla.fxaa               = r[OFF_R_FXAA_EN];
        g_vanilla.responsiveAA       = r[OFF_R_RESPONSIVE_AA_EN];
        g_vanilla.effectSSR          = r[OFF_R_EFFECT_SSR_EN];
        g_vanilla.effectMeshLight    = r[OFF_R_EFFECT_MESH_LIGHT_EN];
        g_vanilla.reducedTransparent = *reinterpret_cast<int32_t*>(r + OFF_R_REDUCED_TRANSPARENT);
        g_vanilla.asyncEn            = r[OFF_R_ASYNC_EN_CUR];
        g_vanilla.useCAS             = r[OFF_R_USE_CAS];
        g_vanilla.foliageV2          = r[OFF_R_FOLIAGE_V2];
        g_vanilla.geomAO             = *reinterpret_cast<int32_t*>(r + OFF_R_GEOM_AO_QUALITY);

        uint8_t* lodPtr = *reinterpret_cast<uint8_t**>(r + OFF_R_LOD_SETTINGS_PTR);
        if (IsValidPtr((uintptr_t)lodPtr)) {
            g_vanilla.lodMax = *reinterpret_cast<float*>(lodPtr + 0x10);
            g_vanilla.lodMin = *reinterpret_cast<float*>(lodPtr + 0x14);
        }

        if (IsValidPtr((uintptr_t)rc)) {
            g_vanilla.rcUpscale       = *reinterpret_cast<int32_t*>(rc + OFF_RC_UPSCALE_TYPE);
            g_vanilla.rcEffectVol     = *reinterpret_cast<float*>(rc + OFF_RC_EFFECT_VOLUME);
            g_vanilla.rcRenderMethod  = *reinterpret_cast<int32_t*>(rc + OFF_RC_RENDERING_METHOD);
            g_vanilla.rcAA            = *reinterpret_cast<int32_t*>(rc + OFF_RC_ANTI_ALIASING);
            g_vanilla.rcDeinterlace   = *reinterpret_cast<int32_t*>(rc + OFF_RC_DEINTERLACE_TYPE);
            g_vanilla.rcCAS           = *reinterpret_cast<int32_t*>(rc + OFF_RC_FIDELITYFX_CAS);
            g_vanilla.rcShadowQ       = *reinterpret_cast<int32_t*>(rc + OFF_RC_SHADOW_QUALITY);
            g_vanilla.rcContactShadow = *reinterpret_cast<int32_t*>(rc + OFF_RC_CONTACT_SHADOW);
            g_vanilla.rcTransparentQ  = *reinterpret_cast<int32_t*>(rc + OFF_RC_TRANSPARENT_QUAL);
            g_vanilla.rcMeshQ         = *reinterpret_cast<int32_t*>(rc + OFF_RC_MESH_QUALITY);
            g_vanilla.rcTexQ          = *reinterpret_cast<int32_t*>(rc + OFF_RC_TEXTURE_QUAL);
            g_vanilla.rcAO            = *reinterpret_cast<int32_t*>(rc + OFF_RC_AO_SETTING);
            g_vanilla.rcSSSSS         = *reinterpret_cast<int32_t*>(rc + OFF_RC_SSSSS_SETTING);
            g_vanilla.rcSSR           = *reinterpret_cast<int32_t*>(rc + OFF_RC_SSR_SETTING);
            g_vanilla.rcLensDistort   = *reinterpret_cast<int32_t*>(rc + OFF_RC_LENS_DISTORTION);
            g_vanilla.rcVRS           = *reinterpret_cast<int32_t*>(rc + OFF_RC_VRS_SETTING);
            g_vanilla.rcMotionBlur    = rc[OFF_RC_MOTION_BLUR];
            g_vanilla.rcDoF           = rc[OFF_RC_DOF];
            g_vanilla.rcGodRay        = rc[OFF_RC_GOD_RAY];
            g_vanilla.rcBloom         = rc[OFF_RC_BLOOM];
            g_vanilla.rcLensFlare     = rc[OFF_RC_LENS_FLARE];
            g_vanilla.rcChromatic     = rc[OFF_RC_CHROMATIC_AB];
            g_vanilla.rcFilmGrain     = rc[OFF_RC_FILM_GRAIN];
        }
        uint8_t* texMgr = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_TEX_MGR);
        if (IsValidPtr((uintptr_t)texMgr)) {
            g_vanilla.texMgrMipBias = *reinterpret_cast<uint32_t*>(texMgr + 0x14);
        }
        g_vanillaCaptured = true;
        LogInfo("Captured Vanilla Renderer Baseline: IQ=%.2f DynSh=%u SmallCull=%u(%.4f) TexBias=%d/%d Swing=%u FoliageV2=%u LodMax=%.2f LodMin=%.2f | RC: Upscale=%d Method=%d AA=%d ShQ=%d AO=%d EffVol=%.2f",
            g_vanilla.imageQualityRate, g_vanilla.dynamicShadow, g_vanilla.smallObjCullEn, g_vanilla.smallObjCullRatio,
            g_vanilla.texBias, g_vanilla.texCutBias, g_vanilla.swingEn, g_vanilla.foliageV2,
            g_vanilla.lodMax, g_vanilla.lodMin,
            g_vanilla.rcUpscale, g_vanilla.rcRenderMethod, g_vanilla.rcAA, g_vanilla.rcShadowQ, g_vanilla.rcAO, g_vanilla.rcEffectVol);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LogWarn("Exception while capturing vanilla Renderer baseline");
    }
}

static void ApplyEngineSettingsSafe(float drsScale, bool forceApply) {
    __try {
        if (!g_re8Base || !g_hooksVerified) return;
        uint8_t* r = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_RENDERER);
        if (!IsValidPtr((uintptr_t)r)) return;
        uint8_t* rc = *reinterpret_cast<uint8_t**>(r + OFF_R_RENDER_CONFIG_PTR);
        if (!IsValidPtr((uintptr_t)rc)) return;
        uint8_t* shadowMgr = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_SHADOW_MGR);
        uint8_t* meshMgr   = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_MESH_MGR);
        uint8_t* primMgr   = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_PRIMITIVE_MGR);
        uint8_t* texMgr    = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_TEX_MGR);

        if (!g_vanillaCaptured) {
            CaptureVanillaSafe(r, rc);
        }

        auto fnSetDynShadow    = reinterpret_cast<FnSetDynShadow>(g_re8Base + RVA_FN_SET_DYNAMIC_SHADOW);
        auto fnSetShadowSz     = reinterpret_cast<FnSetShadowSz>(g_re8Base + RVA_FN_SHADOW_SET_MAP_SIZE);
        auto fnSetShadowMd     = reinterpret_cast<FnSetShadowMd>(g_re8Base + RVA_FN_SHADOW_SET_MODE);
        auto fnSetShadowPrec   = reinterpret_cast<FnSetShadowPrec>(g_re8Base + RVA_FN_SHADOW_SET_PREC);
        auto fnSetLightCullRes = reinterpret_cast<FnSetLightCullRes>(g_re8Base + RVA_FN_LIGHT_SET_CULL_RES);
        auto fnSetVfxDepthOcc  = reinterpret_cast<FnSetVfxDepthOcc>(g_re8Base + RVA_FN_LIGHT_SET_VFX_OCC);
        auto fnSetAA           = reinterpret_cast<FnSetAA>(g_re8Base + RVA_FN_RC_SET_AA);
        auto fnSetMeshQ      = reinterpret_cast<FnSetMeshQ>(g_re8Base + RVA_FN_RC_SET_MESH_QUAL);
        auto fnSetShadowQ    = reinterpret_cast<FnSetShadowQ>(g_re8Base + RVA_FN_RC_SET_SHADOW_QUAL);
        auto fnSetTexQ       = reinterpret_cast<FnSetTexQ>(g_re8Base + RVA_FN_RC_SET_TEX_QUAL);
        auto fnSetTexMipBias = reinterpret_cast<FnSetTexMipBias>(g_re8Base + RVA_FN_RC_SET_TEX_MIP_BIAS);
        auto fnSetTransQ     = reinterpret_cast<FnSetTransQ>(g_re8Base + RVA_FN_RC_SET_TRANS_QUAL);
        auto fnSetVRS        = reinterpret_cast<FnSetVRS>(g_re8Base + RVA_FN_RC_SET_VRS);

        // Preset 0 = Restore vanilla baseline (for clean A/B benchmarking!)
        if (g_cfg.preset == 0) {
            if (!forceApply) return;
            *reinterpret_cast<float*>(r + OFF_R_IMAGE_QUALITY_RATE) = g_vanilla.imageQualityRate;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_UPSCALE_TYPE)   = g_vanilla.rcUpscale;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_RENDERING_METHOD) = g_vanilla.rcRenderMethod;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_DEINTERLACE_TYPE) = g_vanilla.rcDeinterlace;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_FIDELITYFX_CAS)   = g_vanilla.rcCAS;
            fnSetAA(rc, g_vanilla.rcAA);
            fnSetVRS(rc, g_vanilla.rcVRS);
            r[OFF_R_SHADOW_CACHE_EN] = g_vanilla.shadowCacheEn;
            r[OFF_R_SST_CULL_EN] = g_vanilla.sstCullEn;
            fnSetDynShadow(r, g_vanilla.dynamicShadow);
            fnSetShadowQ(rc, g_vanilla.rcShadowQ);
            fnSetMeshQ(rc, g_vanilla.rcMeshQ);
            if (IsValidPtr((uintptr_t)meshMgr)) {
                meshMgr[0x1D] = g_vanilla.meshCpuCullEn;
                meshMgr[0x23] = g_vanilla.meshZPrepassDis;
                meshMgr[0x26] = g_vanilla.meshGpuShadowCull;
                meshMgr[0x27] = g_vanilla.meshGpuShadowNonSkinCull;
                *reinterpret_cast<int32_t*>(meshMgr + 0x34) = g_vanilla.meshLodBias;
                SetMeshLodRateWithRefreshSafe(meshMgr, g_vanilla.meshLodScale);
            }
            g_adaptiveFxaaPaused.store(false, std::memory_order_relaxed);
            g_adaptiveCasPaused.store(false, std::memory_order_relaxed);
            if (IsValidPtr((uintptr_t)shadowMgr)) {
                *reinterpret_cast<uint32_t*>(shadowMgr + 0x2A60) = g_vanilla.maxDynShadowUpdate;
                *reinterpret_cast<int32_t*>(shadowMgr + 0x2A84)  = g_vanilla.fwdLightingLevel;
                *reinterpret_cast<float*>(shadowMgr + 0x2A54)    = g_vanilla.lightEffectiveRangeScale;
                fnSetLightCullRes(shadowMgr, g_vanilla.lightCullingRes);
                if (*reinterpret_cast<int32_t*>(shadowMgr + 0xA8) != g_vanilla.shadowPrecision) {
                    fnSetShadowPrec(shadowMgr, g_vanilla.shadowPrecision);
                }
                if (shadowMgr[0x2A80] != g_vanilla.vfxDepthOcclusion) {
                    fnSetVfxDepthOcc(shadowMgr, g_vanilla.vfxDepthOcclusion);
                }
            }
            if (g_vanilla.speedTreeCaptured) {
                uint8_t* stMgr = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_SPEEDTREE_MGR);
                if (IsValidPtr((uintptr_t)stMgr)) {
                    uint8_t* stImpl = *reinterpret_cast<uint8_t**>(stMgr + 8);
                    if (IsValidPtr((uintptr_t)stImpl)) {
                        stImpl[0x11C] = g_vanilla.speedTreeWind;
                        stImpl[0x11D] = g_vanilla.speedTreeGust;
                    }
                }
            }
            if (IsValidPtr((uintptr_t)primMgr)) {
                primMgr[0x23E4] = g_vanilla.primDisableAllShadow;
                *reinterpret_cast<int32_t*>(primMgr + 0x3834) = g_vanilla.primParticleLightRes;
            }
            fnSetTransQ(rc, g_vanilla.rcTransparentQ);
            r[OFF_R_SMALL_CULL_EN] = g_vanilla.smallObjCullEn;
            *reinterpret_cast<float*>(r + OFF_R_SMALL_CULL_RATIO) = g_vanilla.smallObjCullRatio;
            *reinterpret_cast<float*>(r + OFF_R_SHADOW_LOD_BIAS) = g_vanilla.defaultShadowLodBias;
            *reinterpret_cast<int32_t*>(r + OFF_R_TEX_BIAS) = g_vanilla.texBias;
            *reinterpret_cast<int32_t*>(r + OFF_R_TEX_CUT_BIAS) = g_vanilla.texCutBias;
            if (IsValidPtr((uintptr_t)texMgr)) {
                fnSetTexQ(rc, g_vanilla.rcTexQ);
                fnSetTexMipBias(rc, g_vanilla.texMgrMipBias);
            }
            r[OFF_R_SWING_EN] = g_vanilla.swingEn;
            r[OFF_R_SWING_UPDATE] = g_vanilla.swingUpdate;
            r[OFF_R_SWING_ON_SHADOW_EN] = g_vanilla.swingOnShadow;
            r[OFF_R_USER_VS_ON_SHADOW_EN] = g_vanilla.userVsOnShadow;
            r[OFF_R_RESPONSIVE_AA_EN] = g_vanilla.responsiveAA;
            r[OFF_R_EFFECT_SSR_EN] = g_vanilla.effectSSR;
            r[OFF_R_EFFECT_MESH_LIGHT_EN] = g_vanilla.effectMeshLight;
            *reinterpret_cast<int32_t*>(r + OFF_R_REDUCED_TRANSPARENT) = g_vanilla.reducedTransparent;
            r[OFF_R_ASYNC_EN_REQ] = g_vanilla.asyncEn;
            r[OFF_R_USE_CAS] = g_vanilla.useCAS;
            r[OFF_R_FOLIAGE_V2] = g_vanilla.foliageV2;
            *reinterpret_cast<int32_t*>(r + OFF_R_GEOM_AO_QUALITY) = g_vanilla.geomAO;
            *reinterpret_cast<float*>(rc + OFF_RC_EFFECT_VOLUME) = g_vanilla.rcEffectVol;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_CONTACT_SHADOW) = g_vanilla.rcContactShadow;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_TRANSPARENT_QUAL) = g_vanilla.rcTransparentQ;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_MESH_QUALITY) = g_vanilla.rcMeshQ;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_AO_SETTING) = g_vanilla.rcAO;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_SSSSS_SETTING) = g_vanilla.rcSSSSS;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_SSR_SETTING) = g_vanilla.rcSSR;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_LENS_DISTORTION) = g_vanilla.rcLensDistort;
            rc[OFF_RC_MOTION_BLUR] = g_vanilla.rcMotionBlur;
            rc[OFF_RC_DOF] = g_vanilla.rcDoF;
            rc[OFF_RC_GOD_RAY] = g_vanilla.rcGodRay;
            rc[OFF_RC_BLOOM] = g_vanilla.rcBloom;
            rc[OFF_RC_LENS_FLARE] = g_vanilla.rcLensFlare;
            rc[OFF_RC_CHROMATIC_AB] = g_vanilla.rcChromatic;
            rc[OFF_RC_FILM_GRAIN] = g_vanilla.rcFilmGrain;
            g_lastAppliedShadowMode = ShadowMode::Vanilla;
            g_lastAppliedShadowSize = 0;
            LogInfo("Restored Vanilla engine baseline (Preset 0)");
            return;
        }

        // 1. Resolution Scale + AMD FSR 1.0 + Interlaced Rendering
        float clampedScale = std::clamp(drsScale, 0.25f, 1.0f);
        g_activeScale.store(clampedScale, std::memory_order_relaxed);
        g_stats.activeScale = clampedScale;

        // If scale >= 96%, run crisp Native resolution + FidelityFX CAS sharpening.
        // Below 96%, use AMD FSR 1.0 EASU+RCAS. Note: layer.Scene::update (0x1449B05EA) only
        // rebuilds FSR render targets when UpscaleType changes, so toggle 4 <-> 3 ONLY when
        // clampedScale actually changes — keeping RT size 100% synced with hk_GetFSRScale()
        // and shader constant buffer 0x1449D06D7, with ZERO spurious mid-gameplay reallocations!
        bool useFsrNow = g_cfg.forceFSR && (clampedScale < 0.96f);
        bool scaleActuallyChanged = (g_lastPushedScale > 0.0f) && (std::fabs(clampedScale - g_lastPushedScale) > 0.004f);
        if (useFsrNow) {
            if (scaleActuallyChanged) {
                g_activeFsrSlot = (g_activeFsrSlot == 4) ? 3 : 4;
                g_fsrResizeCount.fetch_add(1, std::memory_order_relaxed);
            }
            *reinterpret_cast<int32_t*>(rc + OFF_RC_UPSCALE_TYPE) = g_activeFsrSlot;
            *reinterpret_cast<float*>(r + OFF_R_IMAGE_QUALITY_RATE) = clampedScale;
            g_lastPushedScale = clampedScale;
            g_pendingFsrSettle = false;
        } else {
            *reinterpret_cast<int32_t*>(rc + OFF_RC_UPSCALE_TYPE) = 0;
            *reinterpret_cast<float*>(r + OFF_R_IMAGE_QUALITY_RATE) = (clampedScale >= 0.96f) ? 1.0f : clampedScale;
            g_lastPushedScale = clampedScale;
            g_pendingFsrSettle = false;
        }
        bool baseUseCas = (!useFsrNow && g_cfg.fidelityFXCAS);
        float pCas = g_gpuPressure.load(std::memory_order_relaxed);
        bool casPaused = g_adaptiveCasPaused.load(std::memory_order_relaxed);
        if (baseUseCas) {
            // Adaptive flash-free CAS shedding under heavy GPU load (CASScaling ~1.85ms -> CopyImageWithDepth ~0.30ms = -1.55ms!)
            // Normal 30 FPS scenes (p < 0.50) keep crisp FidelityFX CASScaling; zero RT rebuilds on toggle!
            if (!casPaused && pCas >= 0.50f)     casPaused = true;
            else if (casPaused && pCas <= 0.18f) casPaused = false;
        } else {
            casPaused = false;
        }
        g_adaptiveCasPaused.store(casPaused, std::memory_order_relaxed);
        bool useCasNow = baseUseCas && !casPaused;
        r[OFF_R_USE_CAS] = useCasNow ? 1 : 0;
        // RenderConfig+0x28 (verified @ 0x049AEE59): 0=Default, 1=Off, 2=On
        *reinterpret_cast<int32_t*>(rc + OFF_RC_FIDELITYFX_CAS) = useCasNow ? 2 : 1;

        // Force VRS OFF (known RE8 white-patch / lighting glitch culprit on low-end GPUs!)
        fnSetVRS(rc, 0);

        // Disable Async Compute queue on Intel UHD 630 (single-engine Gen9.5 iGPU has no
        // separate async compute pipe -> eliminates +10-13ms cross-queue preemption stalls!)
        if (g_cfg.disableAsyncCompute) {
            r[OFF_R_ASYNC_EN_REQ] = 0;
        } else {
            r[OFF_R_ASYNC_EN_REQ] = g_vanilla.asyncEn;
        }

        // RenderingMethod: 0=Normal, 2=Interlaced; DeinterlaceType: 0=Fast, 1=Fine, 2=TemporalBlend (smooth!)
        *reinterpret_cast<int32_t*>(rc + OFF_RC_RENDERING_METHOD) = g_cfg.interlaceEnable ? 2 : 0;
        *reinterpret_cast<int32_t*>(rc + OFF_RC_DEINTERLACE_TYPE) = g_cfg.deinterlaceType;

        // 2. Shadows
        // CRITICAL: ALWAYS keep ShadowCacheEnable=1 & SSTCullingEnable=1!
        r[OFF_R_SHADOW_CACHE_EN] = 1;
        r[OFF_R_SST_CULL_EN] = 1;

        if (forceApply || g_lastAppliedShadowMode != g_cfg.shadows) {
            if (g_cfg.shadows == ShadowMode::Off) {
                fnSetShadowQ(rc, 0);
                fnSetDynShadow(r, 0);
                *reinterpret_cast<int32_t*>(rc + OFF_RC_CONTACT_SHADOW) = 0;
                r[OFF_R_SHADOW_CACHE_EN] = 1;
                r[OFF_R_SST_CULL_EN] = 1;
                *reinterpret_cast<float*>(r + OFF_R_SHADOW_LOD_BIAS) = 3.0f;
                if (IsValidPtr((uintptr_t)shadowMgr)) {
                    if (*reinterpret_cast<int32_t*>(shadowMgr + 0xA8) != 1) fnSetShadowPrec(shadowMgr, 1);
                    fnSetShadowSz(shadowMgr, 128u);
                    fnSetShadowMd(shadowMgr, 1);
                    if (shadowMgr[0x2A80] != 0) fnSetVfxDepthOcc(shadowMgr, 0);
                    g_lastAppliedShadowSize = 128u;
                }
            } else if (g_cfg.shadows == ShadowMode::Ultra128) {
                // CACHED128: Static shadows bake ONCE at 128px (walls block light!), Dynamic shadows OFF -> ~0ms steady-state!
                fnSetShadowQ(rc, 0);
                fnSetDynShadow(r, 0);
                *reinterpret_cast<int32_t*>(rc + OFF_RC_CONTACT_SHADOW) = 0;
                r[OFF_R_SHADOW_CACHE_EN] = 1;
                r[OFF_R_SST_CULL_EN] = 1;
                *reinterpret_cast<float*>(r + OFF_R_SHADOW_LOD_BIAS) = 3.0f;
                if (IsValidPtr((uintptr_t)shadowMgr)) {
                    if (*reinterpret_cast<int32_t*>(shadowMgr + 0xA8) != 1) fnSetShadowPrec(shadowMgr, 1);
                    fnSetShadowSz(shadowMgr, 128u);
                    fnSetShadowMd(shadowMgr, 1);
                    if (shadowMgr[0x2A80] != g_vanilla.vfxDepthOcclusion) fnSetVfxDepthOcc(shadowMgr, g_vanilla.vfxDepthOcclusion);
                    g_lastAppliedShadowSize = 128u;
                }
            } else if (g_cfg.shadows == ShadowMode::Low256) {
                // DYN128: Both static cached + dynamic shadows at 128px
                fnSetShadowQ(rc, 0);
                fnSetDynShadow(r, 1);
                *reinterpret_cast<int32_t*>(rc + OFF_RC_CONTACT_SHADOW) = 0;
                r[OFF_R_SHADOW_CACHE_EN] = 1;
                r[OFF_R_SST_CULL_EN] = 1;
                *reinterpret_cast<float*>(r + OFF_R_SHADOW_LOD_BIAS) = 3.0f;
                if (IsValidPtr((uintptr_t)shadowMgr)) {
                    if (*reinterpret_cast<int32_t*>(shadowMgr + 0xA8) != 1) fnSetShadowPrec(shadowMgr, 1);
                    fnSetShadowSz(shadowMgr, 128u);
                    fnSetShadowMd(shadowMgr, 1);
                    if (shadowMgr[0x2A80] != g_vanilla.vfxDepthOcclusion) fnSetVfxDepthOcc(shadowMgr, g_vanilla.vfxDepthOcclusion);
                    g_lastAppliedShadowSize = 128u;
                }
            } else {
                fnSetDynShadow(r, 1);
                fnSetShadowQ(rc, g_vanilla.rcShadowQ);
                *reinterpret_cast<float*>(r + OFF_R_SHADOW_LOD_BIAS) = g_vanilla.defaultShadowLodBias;
                if (IsValidPtr((uintptr_t)shadowMgr)) {
                    if (*reinterpret_cast<int32_t*>(shadowMgr + 0xA8) != g_vanilla.shadowPrecision) {
                        fnSetShadowPrec(shadowMgr, g_vanilla.shadowPrecision);
                    }
                    if (shadowMgr[0x2A80] != g_vanilla.vfxDepthOcclusion) {
                        fnSetVfxDepthOcc(shadowMgr, g_vanilla.vfxDepthOcclusion);
                    }
                }
                g_lastAppliedShadowSize = 0;
            }
            g_lastAppliedShadowMode = g_cfg.shadows;
        } else {
            if (g_cfg.shadows == ShadowMode::Off || g_cfg.shadows == ShadowMode::Ultra128) {
                // Re-enforce ShQ=0 (LOWEST) & ContactShadow=0 every cycle!
                // Savegame load resets RenderConfig back to ShQ=2 & ContactShadow=1,
                // which adds +6-8ms of screen-space contact shadow & multi-tap PCF work!
                *reinterpret_cast<int32_t*>(rc + OFF_RC_SHADOW_QUALITY) = 0;
                *reinterpret_cast<int32_t*>(rc + OFF_RC_CONTACT_SHADOW) = 0;
                if (r[OFF_R_DYNAMIC_SHADOW_EN] != 0) fnSetDynShadow(r, 0);
                *reinterpret_cast<float*>(r + OFF_R_SHADOW_LOD_BIAS) = 3.0f;
                if (IsValidPtr((uintptr_t)shadowMgr)) {
                    if (*reinterpret_cast<int32_t*>(shadowMgr + 0xA8) != 1) fnSetShadowPrec(shadowMgr, 1);
                    if (*reinterpret_cast<uint32_t*>(shadowMgr + 0xA0) != 128u) {
                        fnSetShadowSz(shadowMgr, 128u);
                        fnSetShadowMd(shadowMgr, 1);
                    }
                    if (g_cfg.shadows == ShadowMode::Off && shadowMgr[0x2A80] != 0) {
                        fnSetVfxDepthOcc(shadowMgr, 0);
                    }
                }
            } else if (g_cfg.shadows == ShadowMode::Low256) {
                *reinterpret_cast<int32_t*>(rc + OFF_RC_SHADOW_QUALITY) = 0;
                *reinterpret_cast<int32_t*>(rc + OFF_RC_CONTACT_SHADOW) = 0;
                *reinterpret_cast<float*>(r + OFF_R_SHADOW_LOD_BIAS) = 3.0f;
                if (IsValidPtr((uintptr_t)shadowMgr)) {
                    if (*reinterpret_cast<int32_t*>(shadowMgr + 0xA8) != 1) fnSetShadowPrec(shadowMgr, 1);
                    if (*reinterpret_cast<uint32_t*>(shadowMgr + 0xA0) != 128u) {
                        fnSetShadowSz(shadowMgr, 128u);
                        fnSetShadowMd(shadowMgr, 1);
                    }
                }
            }
        }

        // 3. Anti-Aliasing, AO, SSR, SSSSS, Post-Processing
        // Note: Do NOT auto-shed FXAA (0) -> NONE (4)! Verified in PrepareOutput::draw (0x049CA0BB):
        // when AA==4 and PostFX are OFF, RE8 moves FSR BEFORE Tonemap, forcing Tonemap to run at
        // native 1280x720 (1.78ms instead of 0.55ms at 768x432) -> +1.0ms net regression + worse edges!
        g_adaptiveFxaaPaused.store(false, std::memory_order_relaxed);
        if (g_cfg.disableAA || g_cfg.aaMode == 4) {
            fnSetAA(rc, 4); // NONE
            r[OFF_R_FXAA_EN] = 0;
            r[OFF_R_RESPONSIVE_AA_EN] = 0;
        } else {
            // 0=FXAA (keeps Tonemap at render res 768x432 + LDR FSR!), 1=TAA, 2=FXAA_TAA, 3=SMAA
            fnSetAA(rc, g_cfg.aaMode);
            r[OFF_R_RESPONSIVE_AA_EN] = (g_cfg.aaMode == 1 || g_cfg.aaMode == 2) ? 1 : 0;
        }
        if (g_cfg.disableAO) {
            *reinterpret_cast<int32_t*>(rc + OFF_RC_AO_SETTING) = 5; // Quality::NONE (0=LOWEST,1=LOW,2=STD,3=HIGH,4=HIGHEST,5=NONE)
            *reinterpret_cast<int32_t*>(r + OFF_R_GEOM_AO_QUALITY) = 0;
        }
        if (g_cfg.disableSSR) {
            *reinterpret_cast<int32_t*>(rc + OFF_RC_SSR_SETTING) = 0;
            r[OFF_R_EFFECT_SSR_EN] = 0;
        }
        if (g_cfg.disableSSSSS) {
            *reinterpret_cast<int32_t*>(rc + OFF_RC_SSSSS_SETTING) = 0;
        }
        if (g_cfg.disablePostFX) {
            rc[OFF_RC_BLOOM] = 0;
            rc[OFF_RC_DOF] = 0;
            rc[OFF_RC_LENS_FLARE] = 0;
            *reinterpret_cast<int32_t*>(rc + OFF_RC_LENS_DISTORTION) = 2; // LensDistortionSetting::OFF (0=ON,1=DistortionOnly,2=OFF)
            rc[OFF_RC_FILM_GRAIN] = 0;
            rc[OFF_RC_CHROMATIC_AB] = 0;
            rc[OFF_RC_GOD_RAY] = 0;
            rc[OFF_RC_MOTION_BLUR] = 0;
        }

        // 4. Geometry Culling, Z-Prepass, Mesh LOD, Forward/Particle Lighting, Physics/Swing, VFX
        int vdiag = g_visDiagMode.load(std::memory_order_relaxed);
        bool diagNoSmallCull = (vdiag == 1 || vdiag == 2 || vdiag == 5);
        bool diagNoCpuCull   = (vdiag == 2);
        bool diagVanillaLod  = (vdiag == 3 || vdiag == 5);
        bool diagZPreOn      = (vdiag == 4 || vdiag == 5);
        bool diagVanillaTex  = (vdiag == 5);

        r[OFF_R_SMALL_CULL_EN] = (g_cfg.smallObjCullEnable && !diagNoSmallCull) ? 1 : 0;
        {
            // Compensate SmallObjCullRatio for render scale & half-width Interlaced resolution!
            // Scene::update (0x049B15DB) computes: thresh = SmallObjCullRatio * max(1/effW, 1/effH).
            // At 435x489 (68% Interlaced), 1/435 is 2.48x larger than 1/1080 -> uncompensated 30px
            // was 4.66x harsher than vanilla 1080p, culling trees, rocks, and characters at short range!
            float outW = (g_stats.outWidth  > 0) ? static_cast<float>(g_stats.outWidth)  : 1280.0f;
            float outH = (g_stats.outHeight > 0) ? static_cast<float>(g_stats.outHeight) : 720.0f;
            float effW = outW * clampedScale * (g_cfg.interlaceEnable ? 0.5f : 1.0f);
            float effH = outH * clampedScale;
            float minDim = (effW < effH) ? effW : effH;
            if (minDim < 128.0f) minDim = 128.0f;
            float compensatedRatio = g_cfg.smallObjCullRatio * (minDim / 1080.0f);
            if (compensatedRatio < 1.0f) compensatedRatio = 1.0f;
            if (compensatedRatio > 64.0f) compensatedRatio = 64.0f;
            *reinterpret_cast<float*>(r + OFF_R_SMALL_CULL_RATIO) = compensatedRatio;
        }

        if (g_cfg.disableSwing) {
            r[OFF_R_SWING_EN] = 0;
            r[OFF_R_SWING_UPDATE] = 0;
            r[OFF_R_SWING_ON_SHADOW_EN] = 0;
            r[OFF_R_USER_VS_ON_SHADOW_EN] = 0;
        } else {
            r[OFF_R_SWING_EN] = 1;
            r[OFF_R_SWING_UPDATE] = 1;
        }
        r[OFF_R_FOLIAGE_V2] = g_cfg.disableFoliageV2 ? 0 : g_vanilla.foliageV2;
        r[OFF_R_EFFECT_MESH_LIGHT_EN] = g_cfg.disableEffectLighting ? 0 : 1;
        *reinterpret_cast<float*>(rc + OFF_RC_EFFECT_VOLUME) = std::clamp(g_cfg.effectVolume, 0.05f, 1.0f);
        fnSetTransQ(rc, g_cfg.reducedTransparentBuf ? 0 : g_vanilla.rcTransparentQ); // 0=LOWEST -> sets ReducedTransparentBuffer=1
        // Use MeshQuality=1 (LOW, never 0=LOWEST!) so RE8 never enters MeshQ==0 asset-stripping paths;
        // Safe Smart LOD (hk_MeshCalcBaseLod) handles triangle reduction cleanly within [0 .. numLods-2]!
        int32_t targetMeshQ = diagVanillaLod ? g_vanilla.rcMeshQ : 1;
        if (forceApply || *reinterpret_cast<int32_t*>(rc + OFF_RC_MESH_QUALITY) != targetMeshQ) {
            fnSetMeshQ(rc, targetMeshQ);
        }
        if (IsValidPtr((uintptr_t)meshMgr)) {
            meshMgr[0x1D] = diagNoCpuCull ? 0 : g_vanilla.meshCpuCullEn; // MeshRenderer CPU culling enable
            meshMgr[0x23] = (g_cfg.disableZPrepass && !diagZPreOn) ? 1 : 0; // MeshRenderer::ZPrepassDisable
            // When ShadowMode::Off, disable GPU shadow mesh culling dispatches (verified @ 0x04A9F60F / 0x04AA00B2 / 0x04AA9263),
            // while keeping FrustumCullingInShadow (+0x1F) untouched so off-screen skinning culling (@ 0x04AA4F20) stays active!
            bool disableGpuShCull = (g_cfg.shadows == ShadowMode::Off);
            meshMgr[0x26] = disableGpuShCull ? 0 : g_vanilla.meshGpuShadowCull;
            meshMgr[0x27] = disableGpuShCull ? 0 : g_vanilla.meshGpuShadowNonSkinCull;
            *reinterpret_cast<int32_t*>(meshMgr + 0x34) = diagVanillaLod ? g_vanilla.meshLodBias : g_cfg.meshLodBias; // MeshRenderer::LodBias
            float targetLodRate = diagVanillaLod ? g_vanilla.meshLodScale : ((g_cfg.meshLodScale > 0.1f) ? g_cfg.meshLodScale : 1.75f);
            SetMeshLodRateWithRefreshSafe(meshMgr, targetLodRate);
        }
        if (IsValidPtr((uintptr_t)shadowMgr)) {
            if (g_cfg.shadows == ShadowMode::Off || g_cfg.shadows == ShadowMode::Ultra128) {
                *reinterpret_cast<uint32_t*>(shadowMgr + 0x2A60) = 0u; // LightRenderer::MaxDynamicShadowUpdate = 0
            } else {
                *reinterpret_cast<uint32_t*>(shadowMgr + 0x2A60) = g_vanilla.maxDynShadowUpdate;
            }
            *reinterpret_cast<int32_t*>(shadowMgr + 0x2A84) = g_cfg.forwardLightingLevel; // LightRenderer::ForwardLightingLevel
            // LightRenderer::LightCullingResolution = 1 (Low 16x8 tiles -> 4x fewer clustered light culling thread groups!)
            fnSetLightCullRes(shadowMgr, 1);
            // Smoothly tighten LightRenderer::EffectiveRangeScale (+0x2A54) from 1.00 -> 0.55 under heavy GPU load
            // (~70% fewer overlapping punctual/area light tiles per cluster in crowded multi-light plazas!)
            float pLight = std::clamp(g_gpuPressure.load(std::memory_order_relaxed), 0.0f, 1.0f);
            float targetLightRange = g_vanilla.lightEffectiveRangeScale * (1.0f - 0.45f * pLight);
            *reinterpret_cast<float*>(shadowMgr + 0x2A54) = std::clamp(targetLightRange, 0.50f, 1.0f);
        }
        // Disable SpeedTree wind/gusting vertex math & CB updates when disableSwing is active (verified @ 0x04C74B55!)
        {
            uint8_t* stMgr = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_SPEEDTREE_MGR);
            if (IsValidPtr((uintptr_t)stMgr)) {
                uint8_t* stImpl = *reinterpret_cast<uint8_t**>(stMgr + 8);
                if (IsValidPtr((uintptr_t)stImpl)) {
                    if (!g_vanilla.speedTreeCaptured) {
                        g_vanilla.speedTreeWind = stImpl[0x11C];
                        g_vanilla.speedTreeGust = stImpl[0x11D];
                        g_vanilla.speedTreeCaptured = true;
                    }
                    stImpl[0x11C] = g_cfg.disableSwing ? 0 : g_vanilla.speedTreeWind;
                    stImpl[0x11D] = g_cfg.disableSwing ? 0 : g_vanilla.speedTreeGust;
                }
            }
        }
        if (IsValidPtr((uintptr_t)primMgr)) {
            primMgr[0x23E4] = (g_cfg.shadows == ShadowMode::Off) ? 1 : g_vanilla.primDisableAllShadow; // PrimitiveRenderer::DisableAllShadow
            *reinterpret_cast<int32_t*>(primMgr + 0x3834) = g_cfg.disableParticleLighting ? 4 : g_vanilla.primParticleLightRes; // ParticleLightingResolution (4=Off)
        }

        // 5. Texture Streaming Mip Bias & TextureQuality (keeps VRAM inside fast 8GB Dual-Channel DDR4!)
        int effTexBias = diagVanillaTex ? g_vanilla.texBias : g_cfg.texLoadLevelBias;
        *reinterpret_cast<int32_t*>(r + OFF_R_TEX_BIAS) = effTexBias;
        *reinterpret_cast<int32_t*>(r + OFF_R_TEX_CUT_BIAS) = g_cfg.texLoadLevelCutBias;
        if (IsValidPtr((uintptr_t)texMgr)) {
            int effTexQ = diagVanillaTex ? g_vanilla.rcTexQ : g_cfg.textureQuality;
            if (effTexQ >= 0 && effTexQ <= 4) {
                // Only apply official TextureQuality preset once RenderConfig VRAM budget table is populated (>0)
                uintptr_t budgetOff = 0x80 - static_cast<uintptr_t>(effTexQ) * 4;
                uint32_t budgetVal = *reinterpret_cast<uint32_t*>(rc + budgetOff);
                int32_t curTexQ = *reinterpret_cast<int32_t*>(rc + OFF_RC_TEXTURE_QUAL);
                if (budgetVal > 0 && (forceApply || curTexQ != effTexQ)) {
                    fnSetTexQ(rc, effTexQ);
                }
                // Enforce Renderer+0x42C2 low-VRAM streaming cap for TextureQuality==0 (LOWEST)
                r[OFF_R_TEX_LOW_MEM_MODE] = (effTexQ == 0) ? 1 : 0;
            }
            uint32_t targetBias = static_cast<uint32_t>(std::clamp(effTexBias, 0, 12));
            if (*reinterpret_cast<uint32_t*>(texMgr + 0x14) != targetBias) {
                fnSetTexMipBias(rc, targetBias);
            }
        }

    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LogWarn("SEH exception caught inside ApplyEngineSettingsSafe (safely recovered)");
    }
}

} // namespace

void InitRE8EngineHooks() {
    g_re8Base = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    LogInfo("re8.exe base = 0x%llX", (unsigned long long)g_re8Base);

    // 1. Hook getFSRScale (RVA 0x049A7D30)
    static const uint8_t kSigFSR[14] = {
        0x85, 0xC9, 0x74, 0x38, 0x83, 0xE9, 0x01, 0x74, 0x2A, 0x83, 0xE9, 0x01, 0x74, 0x1C
    };
    bool okFSR = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_GET_FSR_SCALE),
        kSigFSR, sizeof(kSigFSR), 14,
        reinterpret_cast<void*>(&hk_GetFSRScale),
        nullptr,
        "RE8::getFSRScale"
    );

    // 2. Hook VolumetricFog::draw (RVA 0x04B216C0) - 15-byte clean prologue
    static const uint8_t kSigVFDraw[15] = {
        0x48, 0x89, 0x5C, 0x24, 0x10, 0x48, 0x89, 0x6C, 0x24, 0x18, 0x56, 0x48, 0x83, 0xEC, 0x20
    };
    bool okVFDraw = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_VOLFOG_DRAW),
        kSigVFDraw, sizeof(kSigVFDraw), 15,
        reinterpret_cast<void*>(&hk_VolFogDraw),
        reinterpret_cast<void**>(&g_origVolFogDraw),
        "RE8::VolumetricFog::draw"
    );

    // 3. Hook VolumetricFog::update (RVA 0x04B22A40) - 15-byte clean prologue
    static const uint8_t kSigVFUpd[15] = {
        0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57, 0x48, 0x83, 0xEC, 0x20
    };
    bool okVFUpd = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_VOLFOG_UPDATE),
        kSigVFUpd, sizeof(kSigVFUpd), 15,
        reinterpret_cast<void*>(&hk_VolFogUpdate),
        reinterpret_cast<void**>(&g_origVolFogUpdate),
        "RE8::VolumetricFog::update"
    );

    // 4. Hook Atmosphere::isRenderingEnabled (RVA 0x04ADAAF0) - 13-byte verify, full replacement
    static const uint8_t kSigAtmo[13] = {
        0x48, 0x8B, 0x51, 0x30, 0x80, 0xBA, 0x54, 0x03, 0x00, 0x00, 0x00, 0x74, 0x2A
    };
    bool okAtmo = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_ATMO_IS_RENDERING),
        kSigAtmo, sizeof(kSigAtmo), 14,
        reinterpret_cast<void*>(&hk_AtmosphereIsRenderingEnabled),
        nullptr,
        "RE8::Atmosphere::isRenderingEnabled"
    );

    // 5. Hook ShadowCast::drawCasters (RVA 0x049C6A30) - 18-byte clean PIC prologue
    static const uint8_t kSigShadowDraw[18] = {
        0x40, 0x55, 0x53, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x57,
        0x48, 0x8D, 0xAC, 0x24, 0xD8, 0xFA, 0xFF, 0xFF
    };
    bool okShadowDraw = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_SHADOW_CAST_DRAW),
        kSigShadowDraw, sizeof(kSigShadowDraw), 18,
        reinterpret_cast<void*>(&hk_ShadowCastDraw),
        reinterpret_cast<void**>(&g_origShadowCastDraw),
        "RE8::ShadowCast::drawCasters"
    );

    // 5a. Hook via.render.layer.ShadowCast vtable draw/update (eliminates ALL 19 non-SST shadow casters + 128x128 passes!)
    bool okShDraw = PatchStaticVTableSlot(g_re8Base + RVA_VT_SHADOW_CAST, 14,
        g_re8Base + RVA_FN_SHADOW_CAST_LAYER_DRAW, reinterpret_cast<void*>(&hk_ShadowCastLayerDraw),
        reinterpret_cast<void**>(&g_origShadowCastLayerDraw));
    bool okShUpd = PatchStaticVTableSlot(g_re8Base + RVA_VT_SHADOW_CAST, 15,
        g_re8Base + RVA_FN_SHADOW_CAST_LAYER_UPD, reinterpret_cast<void*>(&hk_ShadowCastLayerUpdate),
        reinterpret_cast<void**>(&g_origShadowCastLayerUpd));

    // 5b. Hook ApplyGeometryAO (RVA 0x049B23A0) - 16-byte clean PIC prologue
    static const uint8_t kSigApplyGao[16] = {
        0x40, 0x53, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x58, 0x48, 0x83, 0x79, 0x18, 0x00
    };
    bool okApplyGao = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_APPLY_GEOMETRY_AO),
        kSigApplyGao, sizeof(kSigApplyGao), 16,
        reinterpret_cast<void*>(&hk_ApplyGeometryAO),
        reinterpret_cast<void**>(&g_origApplyGeomAO),
        "RE8::ApplyGeometryAO"
    );

    // 5c. Hook GeometryAOManager::getController (RVA 0x04AD64A0) - 24-byte full replacement (all 9 callers null-safe!)
    static const uint8_t kSigGetGao[16] = {
        0x48, 0x83, 0xEC, 0x28, 0x48, 0x8B, 0x0D, 0xA5, 0x76, 0xCB, 0x07, 0xE8, 0x50, 0x49, 0x68, 0xFF
    };
    bool okGetGao = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_GET_GAO_CONTROLLER),
        kSigGetGao, sizeof(kSigGetGao), 16,
        reinterpret_cast<void*>(&hk_GetGeometryAOController),
        nullptr,
        "RE8::GeometryAO::getController"
    );

    // 6. Hook real CubemapRecapture (0x072EA088 slot 15) & CubemapLightingReFilter (0x072EA008 slot 14)
    bool okCm1 = PatchStaticVTableSlot(g_re8Base + RVA_VT_CUBEMAP_RECAPTURE, 15,
        g_re8Base + RVA_FN_CUBEMAP_RECAPTURE_UPD, reinterpret_cast<void*>(&hk_CubemapRecaptureUpdate),
        reinterpret_cast<void**>(&g_origCubemapRecaptureUpd));
    bool okCm2 = PatchStaticVTableSlot(g_re8Base + RVA_VT_CUBEMAP_REFILTER, 14,
        g_re8Base + RVA_FN_CUBEMAP_REFILTER_DRAW, reinterpret_cast<void*>(&hk_CubemapReFilterDraw),
        reinterpret_cast<void**>(&g_origCubemapReFilterDraw));
    bool okCubemap = okCm1 && okCm2;

    // 7. Hook MeshSmallObjCull (RVA 0x04A97640) - 15-byte clean PIC prologue (single caller 0x04A7BBBA!)
    static const uint8_t kSigSmallCull[15] = {
        0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x08, 0x57, 0x48, 0x81, 0xEC, 0x90, 0x00, 0x00, 0x00
    };
    bool okSmartCull = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_MESH_SMALL_OBJ_CULL),
        kSigSmallCull, sizeof(kSigSmallCull), 15,
        reinterpret_cast<void*>(&hk_MeshSmallObjCull),
        reinterpret_cast<void**>(&g_origMeshSmallObjCull),
        "RE8::MeshSmallObjCull"
    );

    // 8. Hook Mesh::calcBaseLod (RVA 0x049F6F40) - 14-byte clean PIC prologue (single caller 0x04A9BC32!)
    static const uint8_t kSigCalcLod[14] = {
        0x48, 0x83, 0xEC, 0x28, 0x0F, 0xB6, 0x81, 0xC4, 0x00, 0x00, 0x00, 0x4D, 0x8B, 0xD0
    };
    bool okSafeLod = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_MESH_CALC_BASE_LOD),
        kSigCalcLod, sizeof(kSigCalcLod), 14,
        reinterpret_cast<void*>(&hk_MeshCalcBaseLod),
        reinterpret_cast<void**>(&g_origMeshCalcBaseLod),
        "RE8::Mesh::calcBaseLod"
    );

    // 9. Hook Cloudscape::draw (RVA 0x04B27960) - 16-byte clean PIC prologue (single caller 0x04B29558!)
    static const uint8_t kSigCloud[16] = {
        0x40, 0x55, 0x56, 0x41, 0x57, 0x48, 0x83, 0xEC, 0x40, 0x48, 0x8B, 0x41, 0x30, 0x4D, 0x8B, 0xF8
    };
    bool okCloud = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_CLOUDSCAPE_DRAW),
        kSigCloud, sizeof(kSigCloud), 16,
        reinterpret_cast<void*>(&hk_CloudscapeDraw),
        reinterpret_cast<void**>(&g_origCloudscapeDraw),
        "RE8::Cloudscape::draw"
    );

    // 10. Hook GroundManagerImpl::getPSO (RVA 0x042FF760) - 11B fn + 5B int3 padding = 16B full replacement!
    static const uint8_t kSigGroundPso[11] = {
        0x48, 0x8B, 0x41, 0x10, 0x8B, 0xD2, 0x48, 0x8D, 0x04, 0xD0, 0xC3
    };
    bool okGroundPso = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_GROUND_GET_PSO),
        kSigGroundPso, sizeof(kSigGroundPso), 14,
        reinterpret_cast<void*>(&hk_GroundGetPSO),
        nullptr,
        "RE8::GroundManager::getPSO"
    );

    // 11. Hook DeferredLighting::drawDeferredLight (RVA 0x049C0110) - 15-byte clean PIC prologue!
    static const uint8_t kSigDefLight[15] = {
        0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18
    };
    bool okDefLight = InstallInlineHook(
        reinterpret_cast<void*>(g_re8Base + RVA_FN_DEFERRED_LIGHT_DRAW),
        kSigDefLight, sizeof(kSigDefLight), 15,
        reinterpret_cast<void*>(&hk_DeferredLightDraw),
        reinterpret_cast<void**>(&g_origDeferredLightDraw),
        "RE8::DeferredLighting::drawDeferredLight"
    );

    g_hooksVerified = okFSR || okVFDraw || okVFUpd || okAtmo || okShadowDraw;
    LogInfo("RE8 engine hooks summary: FSR=%d VolFogDraw=%d VolFogUpdate=%d Atmo=%d Cloud=%d Ground=%d Sdsm=%d ShadowCast=%d/%d/%d GeomAO=%d/%d CubemapRecap=%d SmartCull=%d SafeLod=%d",
        okFSR ? 1 : 0, okVFDraw ? 1 : 0, okVFUpd ? 1 : 0, okAtmo ? 1 : 0,
        okCloud ? 1 : 0, okGroundPso ? 1 : 0, okDefLight ? 1 : 0,
        okShadowDraw ? 1 : 0, okShDraw ? 1 : 0, okShUpd ? 1 : 0,
        okApplyGao ? 1 : 0, okGetGao ? 1 : 0, okCubemap ? 1 : 0, okSmartCull ? 1 : 0, okSafeLod ? 1 : 0);
}

void UpdateRE8EnginePerFrame(float currentDrsScale, bool forceApply) {
    ++g_enforcerCounter;
    // Run immediately on config change, DRS change, or FSR 1-frame settle pulse!
    if (forceApply || g_pendingFsrSettle || (g_enforcerCounter % 15 == 0)) {
        ApplyEngineSettingsSafe(currentDrsScale, forceApply);
    } else {
        g_activeScale.store(std::clamp(currentDrsScale, 0.25f, 1.0f), std::memory_order_relaxed);
    }
}

void SetRE8ActiveScale(float scale) {
    scale = std::clamp(scale, 0.20f, 1.0f);
    g_activeScale.store(scale, std::memory_order_relaxed);
    g_stats.activeScale = scale;
}

float GetRE8ActiveScale() {
    return g_activeScale.load(std::memory_order_relaxed);
}

uint64_t GetRE8ShadowCastSkipCount() {
    return g_shadowDrawsSkipped.load(std::memory_order_relaxed);
}

uint64_t GetRE8ShadowLayerSkipCount() {
    return g_shadowLayerSkips.load(std::memory_order_relaxed);
}

uint64_t GetRE8CubemapSkipCount() {
    return g_cubemapSkips.load(std::memory_order_relaxed);
}

uint64_t GetRE8GaoSkipCount() {
    return g_gaoSkips.load(std::memory_order_relaxed);
}

uint32_t GetRE8FsrResizeCount() {
    return g_fsrResizeCount.load(std::memory_order_relaxed);
}

void SetRE8VisDiagMode(int mode) {
    int m = (mode < 0 || mode > 5) ? 0 : mode;
    g_visDiagMode.store(m, std::memory_order_relaxed);
}

int GetRE8VisDiagMode() {
    return g_visDiagMode.load(std::memory_order_relaxed);
}

const char* GetRE8VisDiagName(int mode) {
    switch (mode) {
        case 1: return "NO_SMALL_CULL";
        case 2: return "NO_CPU_CULL";
        case 3: return "VANILLA_LOD";
        case 4: return "ZPREPASS_ON";
        case 5: return "ALL_VIS_VANILLA";
        default: return "NORMAL";
    }
}

void SetRE8CullDiagCapture(bool enable) {
    if (enable) {
        g_cullDiag.Reset();
        g_cullDiag.capturedFrames.fetch_add(1, std::memory_order_relaxed);
        g_cullDiagCapture.store(true, std::memory_order_release);
    } else {
        g_cullDiagCapture.store(false, std::memory_order_release);
    }
}

void SetRE8GpuPressure(float pressure) {
    float p = (pressure < 0.0f) ? 0.0f : ((pressure > 1.0f) ? 1.0f : pressure);
    g_gpuPressure.store(p, std::memory_order_relaxed);
}

float GetRE8GpuPressure() {
    return g_gpuPressure.load(std::memory_order_relaxed);
}

void DumpRE8EngineDiagnostics() {
    LogInfo("========== DIAGNOSTIC SNAPSHOT (Frame %llu) ==========", (unsigned long long)g_stats.frameCount);
    if (g_stats.gpuTempValid || g_stats.cpuTempValid) {
        char tBuf[48];
        if (g_stats.gpuTempValid && g_stats.cpuTempValid)
            snprintf(tBuf, sizeof(tBuf), "GPU:%.0fC CPU:%.0fC", g_stats.gpuTempC, g_stats.cpuTempC);
        else if (g_stats.gpuTempValid)
            snprintf(tBuf, sizeof(tBuf), "GPU:%.0fC", g_stats.gpuTempC);
        else
            snprintf(tBuf, sizeof(tBuf), "CPU:%.0fC", g_stats.cpuTempC);
        LogInfo("Perf: FPS=%.2f | 1%%Low=%.2f | Avg=%.2fms | P99=%.2fms | GPU=%.2fms | CPU=%.2fms | Temp=%s",
            g_stats.fps, g_stats.onePercentLowFps, g_stats.avgFrameMs, g_stats.p99FrameMs,
            g_stats.gpuMs, g_stats.cpuMs, tBuf);
    } else {
        LogInfo("Perf: FPS=%.2f | 1%%Low=%.2f | Avg=%.2fms | P99=%.2fms | GPU=%.2fms | CPU=%.2fms | Temp=N/A",
            g_stats.fps, g_stats.onePercentLowFps, g_stats.avgFrameMs, g_stats.p99FrameMs,
            g_stats.gpuMs, g_stats.cpuMs);
    }
    uint32_t effW = (uint32_t)(g_stats.outWidth * g_stats.activeScale);
    uint32_t effH = (uint32_t)(g_stats.outHeight * g_stats.activeScale);
    LogInfo("Res: Output=%ux%u | Scale=%.3f (Eff=%ux%u%s) | FSR=%d DRS=%d | Interlace=%d(D%d)",
        g_stats.outWidth, g_stats.outHeight, g_stats.activeScale, effW, effH,
        g_cfg.interlaceEnable ? " [HalfW-Temporal]" : "",
        g_cfg.forceFSR ? 1 : 0, g_cfg.drsEnable ? 1 : 0,
        g_cfg.interlaceEnable ? 1 : 0, g_cfg.deinterlaceType);
    LogInfo("DX12: Draws=%u Dispatches=%u CmdLists=%u PSOsTotal=%u SamplersPatched=%u RootSigsPatched=%u VRAM=%llu/%llu MB",
        g_stats.drawCalls, g_stats.dispatches, g_stats.cmdLists, g_stats.psoCreatedTotal,
        g_stats.samplersPatched, g_stats.rootSigsPatched,
        (unsigned long long)g_stats.usedVramMB, (unsigned long long)g_stats.budgetVramMB);
    if (g_stats.batchCount > 0) {
        char buf[512] = {};
        int pos = snprintf(buf, sizeof(buf), "GPU Batch Timings (%d submits): ", g_stats.batchCount);
        for (int i = 0; i < g_stats.batchCount && i < TelemetryStats::kMaxBatches && pos < 480; ++i) {
            pos += snprintf(buf + pos, sizeof(buf) - pos, "[%d]=%.2fms ", i, g_stats.batchGpuMs[i]);
        }
        LogInfo("%s", buf);
    }

    __try {
        uint8_t* r = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_RENDERER);
        if (IsValidPtr((uintptr_t)r)) {
            uint8_t* rc = *reinterpret_cast<uint8_t**>(r + OFF_R_RENDER_CONFIG_PTR);
            LogInfo("Renderer=%p: IQ=%.3f DynSh=%u ShCache=%u SSTCull=%u Async=%u SmallCull=%u(%.1fpx/S%d) TexBias=%d/%d Swing=%u FolV2=%u CAS=%u RedTrans=%d",
                r, *reinterpret_cast<float*>(r + OFF_R_IMAGE_QUALITY_RATE),
                r[OFF_R_DYNAMIC_SHADOW_EN], r[OFF_R_SHADOW_CACHE_EN], r[OFF_R_SST_CULL_EN], r[OFF_R_ASYNC_EN_CUR],
                r[OFF_R_SMALL_CULL_EN], *reinterpret_cast<float*>(r + OFF_R_SMALL_CULL_RATIO),
                (g_cfg.smartWorldCull && g_origMeshSmallObjCull) ? 1 : 0,
                *reinterpret_cast<int32_t*>(r + OFF_R_TEX_BIAS), *reinterpret_cast<int32_t*>(r + OFF_R_TEX_CUT_BIAS),
                r[OFF_R_SWING_EN], r[OFF_R_FOLIAGE_V2], r[OFF_R_USE_CAS],
                *reinterpret_cast<int32_t*>(r + OFF_R_REDUCED_TRANSPARENT));
            if (IsValidPtr((uintptr_t)rc)) {
                LogInfo("  RenderConfig: Upscale=%d EffVol=%.2f Method=%d AA=%d Deint=%d ShQ=%d ContSh=%d VRS=%d MeshQ=%d TexQ=%d TransQ=%d AO=%d SSR=%d SSSS=%d Bloom=%u DoF=%u MB=%u",
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_UPSCALE_TYPE),
                    *reinterpret_cast<float*>(rc + OFF_RC_EFFECT_VOLUME),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_RENDERING_METHOD),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_ANTI_ALIASING),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_DEINTERLACE_TYPE),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_SHADOW_QUALITY),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_CONTACT_SHADOW),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_VRS_SETTING),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_MESH_QUALITY),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_TEXTURE_QUAL),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_TRANSPARENT_QUAL),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_AO_SETTING),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_SSR_SETTING),
                    *reinterpret_cast<int32_t*>(rc + OFF_RC_SSSSS_SETTING),
                    rc[OFF_RC_BLOOM], rc[OFF_RC_DOF], rc[OFF_RC_MOTION_BLUR]);
            }
            uint8_t* sm = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_SHADOW_MGR);
            uint8_t* mm = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_MESH_MGR);
            uint8_t* pm = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_PRIMITIVE_MGR);
            uint8_t* tm = *reinterpret_cast<uint8_t**>(g_re8Base + RVA_GLOBAL_TEX_MGR);
            LogInfo("  ShadowMgr: MapSize=%upx Prec=%d LCull=%d VfxOcc=%u MaxDynSh=%u FwdL=%d | ShSkip=%llu/%llu GaoSkip=%llu CmSkip=%llu Cloud=%llu Gnd=%llu Sdsm=%llu | Mesh: ZPreDis=%u LodBias=%+d LodRate=%.2f | Prim: NoSh=%u PartL=%d | TexBias=%u LowMem=%u",
                IsValidPtr((uintptr_t)sm) ? *reinterpret_cast<uint32_t*>(sm + 0xA0) : 0u,
                IsValidPtr((uintptr_t)sm) ? *reinterpret_cast<int32_t*>(sm + 0xA8) : -1,
                IsValidPtr((uintptr_t)sm) ? *reinterpret_cast<int32_t*>(sm + 0xAC) : -1,
                IsValidPtr((uintptr_t)sm) ? (unsigned)sm[0x2A80] : 0u,
                IsValidPtr((uintptr_t)sm) ? *reinterpret_cast<uint32_t*>(sm + 0x2A60) : 0u,
                IsValidPtr((uintptr_t)sm) ? *reinterpret_cast<int32_t*>(sm + 0x2A84) : -1,
                (unsigned long long)g_shadowDrawsSkipped.load(std::memory_order_relaxed),
                (unsigned long long)g_shadowLayerSkips.load(std::memory_order_relaxed),
                (unsigned long long)g_gaoSkips.load(std::memory_order_relaxed),
                (unsigned long long)g_cubemapSkips.load(std::memory_order_relaxed),
                (unsigned long long)g_cloudSkips.load(std::memory_order_relaxed),
                (unsigned long long)g_groundBilinHits.load(std::memory_order_relaxed),
                (unsigned long long)g_sdsmBypassHits.load(std::memory_order_relaxed),
                IsValidPtr((uintptr_t)mm) ? (unsigned)mm[0x23] : 0u,
                IsValidPtr((uintptr_t)mm) ? *reinterpret_cast<int32_t*>(mm + 0x34) : 0,
                IsValidPtr((uintptr_t)mm) ? *reinterpret_cast<float*>(mm + 0x38) : 0.0f,
                IsValidPtr((uintptr_t)pm) ? (unsigned)pm[0x23E4] : 0u,
                IsValidPtr((uintptr_t)pm) ? *reinterpret_cast<int32_t*>(pm + 0x3834) : -1,
                IsValidPtr((uintptr_t)tm) ? *reinterpret_cast<uint32_t*>(tm + 0x14) : 0u,
                (unsigned)r[OFF_R_TEX_LOW_MEM_MODE]);
            int vd = g_visDiagMode.load(std::memory_order_relaxed);
            uint32_t cCalls = g_cullDiag.calls.load(std::memory_order_relaxed);
            uint32_t cOk    = g_cullDiag.ok.load(std::memory_order_relaxed);
            uint32_t cShSk  = g_cullDiag.skipShadowView.load(std::memory_order_relaxed);
            uint32_t cFail  = g_cullDiag.failOrSeh.load(std::memory_order_relaxed);
            uint32_t cMOk   = g_cullDiag.metaOk.load(std::memory_order_relaxed);
            uint32_t cMFail = g_cullDiag.metaFail.load(std::memory_order_relaxed);
            uint32_t lCalls = g_cullDiag.lodCalls.load(std::memory_order_relaxed);
            uint32_t lProm  = g_cullDiag.lodPromoted.load(std::memory_order_relaxed);
            uint32_t l1L    = g_cullDiag.lod1L.load(std::memory_order_relaxed);
            uint32_t lFx    = g_cullDiag.lodFx.load(std::memory_order_relaxed);
            uint32_t lMx    = g_cullDiag.lodMx.load(std::memory_order_relaxed);
            uint32_t lEm    = g_cullDiag.lodEm.load(std::memory_order_relaxed);
            uint32_t lS0    = g_cullDiag.lodS0.load(std::memory_order_relaxed);
            uint32_t lEr    = g_cullDiag.lodEr.load(std::memory_order_relaxed);
            uint32_t t0 = g_cullDiag.tierCount[0].load(std::memory_order_relaxed), k0 = g_cullDiag.tierCulled[0].load(std::memory_order_relaxed);
            uint32_t t1 = g_cullDiag.tierCount[1].load(std::memory_order_relaxed), k1 = g_cullDiag.tierCulled[1].load(std::memory_order_relaxed);
            uint32_t t2 = g_cullDiag.tierCount[2].load(std::memory_order_relaxed), k2 = g_cullDiag.tierCulled[2].load(std::memory_order_relaxed);
            uint32_t t3 = g_cullDiag.tierCount[3].load(std::memory_order_relaxed), k3 = g_cullDiag.tierCulled[3].load(std::memory_order_relaxed);
            uint32_t t4 = g_cullDiag.tierCount[4].load(std::memory_order_relaxed), k4 = g_cullDiag.tierCulled[4].load(std::memory_order_relaxed);
            float minTh = (cOk > 0) ? BitsToFloat(g_cullDiag.minThreshBits.load(std::memory_order_relaxed)) : 0.0f;
            float maxTh = (cOk > 0) ? BitsToFloat(g_cullDiag.maxThreshBits.load(std::memory_order_relaxed)) : 0.0f;
            float minSc = (cOk > 0) ? BitsToFloat(g_cullDiag.minScaleBits.load(std::memory_order_relaxed))  : 0.0f;
            float maxSc = (cOk > 0) ? BitsToFloat(g_cullDiag.maxScaleBits.load(std::memory_order_relaxed))  : 0.0f;
            LogInfo("  CullDiag(1f): VisDiag=%d(%s) CpuCull=%u GpuShCull=%u/%u GpuP=%.2f | main=%u ok=%u(meta=%u/%u) shSkip=%u err=%u | T0=%u(c%u) T1=%u(c%u) T2=%u(c%u) T3=%u(c%u) T4=%u(c%u) | Lod=%u/%u(1L=%u fx=%u mx=%u em=%u s0=%u er=%u) | th=[%.4f..%.4f] sc=[%.2f..%.2f]",
                vd, GetRE8VisDiagName(vd),
                IsValidPtr((uintptr_t)mm) ? (unsigned)mm[0x1D] : 0u,
                IsValidPtr((uintptr_t)mm) ? (unsigned)mm[0x26] : 0u,
                IsValidPtr((uintptr_t)mm) ? (unsigned)mm[0x27] : 0u,
                g_gpuPressure.load(std::memory_order_relaxed),
                cCalls, cOk, cMOk, cMOk + cMFail, cShSk, cFail,
                t0, k0, t1, k1, t2, k2, t3, k3, t4, k4,
                lProm, lCalls, l1L, lFx, lMx, lEm, lS0, lEr,
                minTh, maxTh, minSc, maxSc);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LogWarn("SEH exception during diagnostic dump");
    }
    LogInfo("======================================================");
}
