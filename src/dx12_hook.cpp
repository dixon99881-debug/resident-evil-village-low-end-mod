#include "dx12_hook.h"
#include "config.h"
#include "hooks_util.h"
#include "re8_engine.h"
#include "font8x8.h"
#include "temp_monitor.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <vector>
#include <unordered_map>
#include <atomic>
#include <mutex>

#pragma comment(lib, "winmm.lib")

namespace {

// =========================================================================
// Function pointer typedefs
// =========================================================================
using FnGetProcAddress = FARPROC(WINAPI*)(HMODULE, LPCSTR);
using FnCreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID, void**);
using FnCreateDXGIFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
using FnD3D12CreateDevice  = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
using FnD3D12SerializeRS   = HRESULT(WINAPI*)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob**, ID3DBlob**);
using FnD3D12SerializeVRS  = HRESULT(WINAPI*)(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC*, ID3DBlob**, ID3DBlob**);

using FnCreateSwapChain        = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using FnCreateSwapChainForHwnd = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using FnPresent                = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using FnPresent1               = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using FnResizeBuffers          = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

using FnCreateCommandQueue     = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMMAND_QUEUE_DESC*, REFIID, void**);
using FnCreateGraphicsPSO      = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
using FnCreateComputePSO       = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
using FnCreatePipelineLibrary  = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device1*, const void*, SIZE_T, REFIID, void**);
using FnCreatePipelineState    = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device2*, const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID, void**);
using FnLoadGraphicsPipeline   = HRESULT(STDMETHODCALLTYPE*)(ID3D12PipelineLibrary*, LPCWSTR, const D3D12_GRAPHICS_PIPELINE_STATE_DESC*, REFIID, void**);
using FnLoadComputePipeline    = HRESULT(STDMETHODCALLTYPE*)(ID3D12PipelineLibrary*, LPCWSTR, const D3D12_COMPUTE_PIPELINE_STATE_DESC*, REFIID, void**);
using FnLoadPipeline           = HRESULT(STDMETHODCALLTYPE*)(ID3D12PipelineLibrary1*, LPCWSTR, const D3D12_PIPELINE_STATE_STREAM_DESC*, REFIID, void**);
using FnCreateCommandList      = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, UINT, D3D12_COMMAND_LIST_TYPE, ID3D12CommandAllocator*, ID3D12PipelineState*, REFIID, void**);
using FnCreateSampler          = void(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_SAMPLER_DESC*, D3D12_CPU_DESCRIPTOR_HANDLE);

using FnExecuteCommandLists    = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
using FnCmdReset               = HRESULT(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12CommandAllocator*, ID3D12PipelineState*);
using FnDrawInstanced          = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT, UINT, UINT);
using FnDrawIndexedInstanced   = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT, UINT, INT, UINT);
using FnDispatch               = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, UINT, UINT);
using FnRSSetViewports         = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_VIEWPORT*);
using FnSetPipelineState       = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12PipelineState*);
using FnOMSetRenderTargets     = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT, const D3D12_CPU_DESCRIPTOR_HANDLE*, BOOL, const D3D12_CPU_DESCRIPTOR_HANDLE*);
using FnExecuteIndirect        = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, ID3D12CommandSignature*, UINT, ID3D12Resource*, UINT64, ID3D12Resource*, UINT64);

using FnD3DCompile = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

// Originals
FnGetProcAddress         g_origGetProcAddress      = nullptr;
FnCreateDXGIFactory1     g_origCreateDXGIFactory1  = nullptr;
FnCreateDXGIFactory2     g_origCreateDXGIFactory2  = nullptr;
FnD3D12CreateDevice      g_origD3D12CreateDevice   = nullptr;
FnD3D12SerializeRS       g_origSerializeRS         = nullptr;
FnD3D12SerializeVRS      g_origSerializeVRS        = nullptr;

FnCreateSwapChain        g_origCreateSwapChain     = nullptr;
FnCreateSwapChainForHwnd g_origCreateSwapChainHwnd = nullptr;
FnPresent                g_origPresent             = nullptr;
FnPresent1               g_origPresent1            = nullptr;
FnResizeBuffers          g_origResizeBuffers       = nullptr;

FnCreateCommandQueue     g_origCreateCommandQueue  = nullptr;
FnCreateGraphicsPSO      g_origCreateGraphicsPSO   = nullptr;
FnCreateComputePSO       g_origCreateComputePSO    = nullptr;
FnCreatePipelineLibrary  g_origCreatePipelineLib   = nullptr;
FnCreatePipelineState    g_origCreatePipelineState = nullptr;
FnLoadGraphicsPipeline   g_origLoadGraphicsPipe    = nullptr;
FnLoadComputePipeline    g_origLoadComputePipe     = nullptr;
FnLoadPipeline           g_origLoadPipeline        = nullptr;
FnCreateCommandList      g_origCreateCommandList   = nullptr;
FnCreateSampler          g_origCreateSampler       = nullptr;

FnExecuteCommandLists    g_origExecuteCommandLists = nullptr;
FnCmdReset               g_origCmdReset            = nullptr;
FnDrawInstanced          g_origDrawInstanced       = nullptr;
FnDrawIndexedInstanced   g_origDrawIndexed         = nullptr;
FnDispatch               g_origDispatch            = nullptr;
FnRSSetViewports         g_origRSSetViewports      = nullptr;
FnSetPipelineState       g_origSetPipelineState    = nullptr;
FnOMSetRenderTargets     g_origOMSetRenderTargets  = nullptr;
FnExecuteIndirect        g_origExecuteIndirect     = nullptr;

// Core DX12 objects
ID3D12Device*       g_device       = nullptr;
ID3D12CommandQueue* g_presentQueue = nullptr;
IDXGISwapChain3*    g_swapChain3   = nullptr;
IDXGIFactory4*      g_factory4     = nullptr;
IDXGIAdapter3*      g_adapter3     = nullptr;
HWND                g_gameHwnd     = nullptr;
uint64_t            g_gpuFreq      = 0;
uint32_t            g_lastLoggedW  = 0;
uint32_t            g_lastLoggedH  = 0;
TempMonitor         g_tempMon;

// Per-frame atomic counters
std::atomic<uint32_t> g_curDraws{ 0 };
std::atomic<uint32_t> g_curDispatches{ 0 };
std::atomic<uint32_t> g_curCmdLists{ 0 };
std::atomic<uint32_t> g_totalPSOs{ 0 };
std::atomic<uint32_t> g_samplersPatched{ 0 };
std::atomic<uint32_t> g_rootSigsPatched{ 0 };
std::atomic<bool>     g_insideModSubmit{ false };
std::atomic<bool>     g_frameGpuStarted{ false };

// Timing / Frame Pacer / DRS state
LARGE_INTEGER g_qpcFreq = {};
LARGE_INTEGER g_lastFrameEndQpc = {};
LARGE_INTEGER g_frameStartQpc = {};
bool          g_timerInit = false;
float         g_frameTimesMs[120] = {};
int           g_frameTimeIdx = 0;
int           g_frameTimeCount = 0;
float         g_smoothedGpuMs = 24.0f;
float         g_smoothedFrameMs = 33.3f;
float         g_drsScale = 0.70f;
int           g_drsCooldown = 0;
int           g_drsOverCount = 0;
int           g_drsUnderCount = 0;
uint64_t      g_lastVramTickMs = 0;

// Session gameplay summary (for concise end-of-session report in single log!)
struct SessionSummary {
    uint64_t gameplayFrames = 0;
    uint64_t framesGe29 = 0;
    uint64_t frames25to29 = 0;
    uint64_t framesLt25 = 0;
    double   sumFrameMs = 0.0;
    double   sumGpuMs = 0.0;
    float    maxGpuMs = 0.0f;
    double   sumScale = 0.0;
    float    minScale = 1.0f;
    float    maxScale = 0.0f;
    uint32_t psoAtGameplayStart = 0;
    bool     gameplayStarted = false;
    // GPU White-Flash Detector totals
    uint32_t whiteFlashesDetected = 0;
    uint32_t flashesWithShadowSkip = 0;
    uint32_t flashesWithPso = 0;
    uint32_t flashesWithFsrResize = 0;
    int      peakFlashLuma = 0;
    // Brief hitch classifier (rawFrameMs > 42ms, i.e. <24fps sub-second dips!)
    uint32_t hitchTotal = 0;
    uint32_t hitchWithPso = 0;
    uint32_t hitchGpuHeavy = 0;
    uint32_t hitchCpuOrWait = 0;
    uint32_t lastFramePso = 0;
} g_session;

// =========================================================================
// Zero-Overhead (<0.02ms) GPU White-Flash Detector (4x4 Backbuffer Probes)
// Copies 16 tiny 2x2px probes per frame BEFORE HUD draw via CopyTextureRegion
// (100% DX12 spec-compliant, non-stalling readback after fence completes).
// =========================================================================
constexpr int      kFlashGridX       = 4;
constexpr int      kFlashGridY       = 4;
constexpr int      kFlashProbes      = kFlashGridX * kFlashGridY; // 16 probes
constexpr uint32_t kFlashProbeStride = 512; // D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT
constexpr uint32_t kFlashSlotBytes   = kFlashProbes * kFlashProbeStride; // 8192 bytes/slot

struct FlashSlotMeta {
    bool     valid = false;
    bool     in3DScene = false;
    uint64_t frameIdx = 0;
    uint64_t tickMs = 0;
    uint32_t draws = 0;
    uint32_t dispatches = 0;
    uint32_t dPso = 0;
    uint64_t dShadowSkip = 0;
    uint32_t dFsrResize = 0;
    float    scale = 0.0f;
    float    gpuMs = 0.0f;
};

struct FlashDetectorState {
    bool     hasPrev = false;
    bool     prevIn3D = false;
    int      prevAvgLuma = 0;
    int      prevMaxLuma = 0;
    int      prevWhite = 0;
    int      prevPureWhite = 0;
    uint32_t prevDraws = 0;
    uint32_t prevDisp = 0;

    bool     active = false;
    uint64_t startFrame = 0;
    uint64_t startTickMs = 0;
    int      durFrames = 0;
    int      baseAvgLuma = 0;
    int      baseMaxLuma = 0;
    int      baseWhite = 0;
    int      basePureWhite = 0;
    int      peakAvgLuma = 0;
    int      peakMaxLuma = 0;
    int      peakWhite = 0;
    int      peakPureWhite = 0;
    uint32_t baseDraws = 0;
    uint32_t baseDisp = 0;
    uint32_t flashDraws = 0;
    uint32_t flashDisp = 0;
    uint32_t sumPso = 0;
    uint64_t sumShadowSkip = 0;
    uint32_t sumFsrResize = 0;
    float    flashScale = 0.0f;
    float    flashGpuMs = 0.0f;

    uint32_t loggedCount = 0;
    uint64_t lastLogTickMs = 0;
    uint64_t lastShadowSkipSnap = 0;
    uint32_t lastPsoSnap = 0;
    uint32_t lastFsrResizeSnap = 0;
} g_flashDet;

static bool Is4ByteUnormFormat(DXGI_FORMAT fmt) {
    return fmt == DXGI_FORMAT_R8G8B8A8_UNORM ||
           fmt == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
           fmt == DXGI_FORMAT_B8G8R8A8_UNORM ||
           fmt == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
}

// =========================================================================
// PSO Metadata Registry (populated ONCE at PSO creation; zero per-frame cost!)
// Parses DXBC/DXIL RDEF/STAT/ISGN chunks + InputLayout + RT/Blend/Cull state
// so 1-frame deep profiles pinpoint exact heavy shaders & render passes!
// =========================================================================
struct PsoMeta {
    bool     isCompute = false;
    uint8_t  numRTs = 0;
    uint8_t  rtvFmt0 = 0;
    uint8_t  dsvFmt = 0;
    uint8_t  blendEn = 0;      // bit0=RT0 blend, bit1=any RT blend
    uint8_t  depthWrite = 0;
    uint8_t  cullMode = 0;     // 1=NONE, 2=FRONT, 3=BACK
    uint8_t  flags = 0;        // bit0=SKIN, bit1=INST, bit2=SM6(DXIL), bit3=RDEF
    uint32_t vsBytes = 0;
    uint32_t psBytes = 0;      // or csBytes for compute
    uint32_t shaderHash = 0;   // FNV1a-32 of PS (or VS if depth-only) / CS
    uint16_t instCount = 0;    // from DXBC STAT chunk if present
    uint16_t texOps = 0;       // from DXBC STAT chunk if present
    char     tag[48] = {};
};

std::mutex g_psoMetaMutex;
std::unordered_map<ID3D12PipelineState*, PsoMeta> g_psoMeta;

static uint32_t Fnv1a32(const uint8_t* data, size_t len) {
    uint32_t h = 2166136261u;
    size_t n = (len > 262144u) ? 262144u : len;
    for (size_t i = 0; i < n; ++i) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

static const char* ShortDxgiFmt(uint8_t fmt) {
    switch (fmt) {
        case 0:  return "NONE";
        case 2:  return "RGBA32F";
        case 10: return "RGBA16F";
        case 11: return "RGBA16U";
        case 24: return "RGB10A2";
        case 26: return "R11G11B10";
        case 28: return "RGBA8";
        case 29: return "RGBA8s";
        case 40: return "D32F";
        case 45: return "D24S8";
        case 49: return "RG8";
        case 56: return "R16F";
        case 61: return "R8";
        case 87: return "BGRA8";
        default: return "FMT";
    }
}

static bool IsPrintableAsciiName(const uint8_t* base, size_t chunkSize, uint32_t off, char* outBuf, size_t outCap) {
    if (off >= chunkSize || outCap < 2) return false;
    size_t len = 0;
    while (off + len < chunkSize && len + 1 < outCap) {
        uint8_t c = base[off + len];
        if (c == 0) break;
        if (c < 33 || c > 126) return false;
        outBuf[len++] = static_cast<char>(c);
    }
    outBuf[len] = '\0';
    return (len >= 2 && off + len < chunkSize && base[off + len] == 0);
}

static bool StrStartsWithNoCase(const char* s, const char* pfx) {
    while (*pfx) {
        char a = *s++, b = *pfx++;
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
        if (a != b) return false;
    }
    return true;
}

static bool IsGenericShaderName(const char* s) {
    static const char* const kGen[] = {
        "Scene", "World", "Camera", "View", "Common", "Global", "System",
        "$Globals", "cbScene", "cbWorld", "cbCamera", "cbView", "cbCommon",
        "cbSystem", "cbGlobal", "Linear", "Point", "Aniso", "Clamp", "Wrap", "Sampler"
    };
    for (const char* g : kGen) {
        if (_stricmp(s, g) == 0) return true;
        if (StrStartsWithNoCase(s, g) && strlen(s) <= strlen(g) + 4) return true;
    }
    return false;
}

static void AppendRdefTag(char* tag, size_t cap, int& count, const char* name) {
    if (count >= 2 || !name || !name[0]) return;
    // Avoid duplicates
    if (count == 1 && strstr(tag, name) != nullptr) return;
    size_t cur = strlen(tag);
    if (cur + 4 >= cap) return;
    if (cur > 0) {
        tag[cur++] = '+';
        tag[cur] = '\0';
    }
    size_t maxCopy = cap - 1 - cur;
    if (maxCopy > 22) maxCopy = 22;
    size_t nlen = strlen(name);
    if (nlen > maxCopy) nlen = maxCopy;
    memcpy(tag + cur, name, nlen);
    tag[cur + nlen] = '\0';
    ++count;
}

static void ParseShaderBytecodeSafe(const void* ptr, size_t len, PsoMeta& out, bool isPrimary) {
    __try {
        if (!ptr || len < 36) return;
        const uint8_t* b = reinterpret_cast<const uint8_t*>(ptr);
        if (isPrimary) {
            out.shaderHash = Fnv1a32(b, len);
        }
        if (b[0] != 'D' || b[1] != 'X' || b[2] != 'B' || b[3] != 'C') return;
        uint32_t chunkCount = *reinterpret_cast<const uint32_t*>(b + 28);
        if (chunkCount == 0 || chunkCount > 32) return;
        if (32u + static_cast<size_t>(chunkCount) * 4u > len) return;

        char rdefTag[48] = {};
        char rdefFallback[32] = {};
        int rdefCnt = 0;

        for (uint32_t c = 0; c < chunkCount; ++c) {
            uint32_t cOff = *reinterpret_cast<const uint32_t*>(b + 32u + c * 4u);
            if (cOff + 8u > len) continue;
            const uint8_t* ch = b + cOff;
            uint32_t cSz = *reinterpret_cast<const uint32_t*>(ch + 4);
            if (static_cast<size_t>(cOff) + 8u + static_cast<size_t>(cSz) > len) continue;
            const uint8_t* cd = ch + 8;

            if ((ch[0] == 'D' && ch[1] == 'X' && ch[2] == 'I' && ch[3] == 'L') ||
                (ch[0] == 'P' && ch[1] == 'S' && ch[2] == 'V' && ch[3] == '0')) {
                out.flags |= 4u; // SM6 DXIL
            } else if (isPrimary && ch[0] == 'S' && ch[1] == 'T' && ch[2] == 'A' && ch[3] == 'T' && cSz >= 64u) {
                // Skip DXIL bitcode-header STAT chunks (cd+8 == "DXIL" or SM6 flag already set)
                bool isDxilStat = ((out.flags & 4u) != 0) ||
                                  (cd[8] == 'D' && cd[9] == 'X' && cd[10] == 'I' && cd[11] == 'L');
                if (!isDxilStat) {
                    uint32_t inst = *reinterpret_cast<const uint32_t*>(cd + 0);
                    uint32_t tex = *reinterpret_cast<const uint32_t*>(cd + 44) +
                                   *reinterpret_cast<const uint32_t*>(cd + 48) +
                                   *reinterpret_cast<const uint32_t*>(cd + 52) +
                                   *reinterpret_cast<const uint32_t*>(cd + 56) +
                                   *reinterpret_cast<const uint32_t*>(cd + 60);
                    if (inst < 65535u && tex < 65535u) {
                        out.instCount = static_cast<uint16_t>(inst);
                        out.texOps    = static_cast<uint16_t>(tex);
                    }
                }
            } else if (isPrimary && ch[0] == 'R' && ch[1] == 'D' && ch[2] == 'E' && ch[3] == 'F' && cSz >= 28u) {
                out.flags |= 8u; // RDEF present
                uint32_t cbCnt = *reinterpret_cast<const uint32_t*>(cd + 0);
                uint32_t cbOff = *reinterpret_cast<const uint32_t*>(cd + 4);
                uint32_t rbCnt = *reinterpret_cast<const uint32_t*>(cd + 8);
                uint32_t rbOff = *reinterpret_cast<const uint32_t*>(cd + 12);
                uint8_t minorV = cd[16];
                uint8_t majorV = cd[17];
                uint32_t rbStride = (majorV > 5u || (majorV == 5u && minorV >= 1u)) ? 40u : 32u;

                // 1) Resource bindings (textures/UAVs/structured buffers — skip samplers type==3!)
                if (rbCnt > 0 && rbCnt <= 128 && rbOff < cSz) {
                    for (uint32_t i = 0; i < rbCnt && rdefCnt < 2; ++i) {
                        size_t eOff = static_cast<size_t>(rbOff) + static_cast<size_t>(i) * rbStride;
                        if (eOff + 8u > cSz) break;
                        uint32_t nameOff = *reinterpret_cast<const uint32_t*>(cd + eOff);
                        uint32_t resType = *reinterpret_cast<const uint32_t*>(cd + eOff + 4);
                        if (resType == 3u) continue; // skip samplers
                        char nm[40] = {};
                        if (IsPrintableAsciiName(cd, cSz, nameOff, nm, sizeof(nm))) {
                            if (!rdefFallback[0]) snprintf(rdefFallback, sizeof(rdefFallback), "%s", nm);
                            if (!IsGenericShaderName(nm)) AppendRdefTag(rdefTag, sizeof(rdefTag), rdefCnt, nm);
                        }
                    }
                }
                // 2) Constant buffers if we still have room
                if (rdefCnt < 2 && cbCnt > 0 && cbCnt <= 64 && cbOff < cSz) {
                    for (uint32_t i = 0; i < cbCnt && rdefCnt < 2; ++i) {
                        size_t eOff = static_cast<size_t>(cbOff) + static_cast<size_t>(i) * 24u;
                        if (eOff + 4u > cSz) break;
                        uint32_t nameOff = *reinterpret_cast<const uint32_t*>(cd + eOff);
                        char nm[40] = {};
                        if (IsPrintableAsciiName(cd, cSz, nameOff, nm, sizeof(nm))) {
                            if (!rdefFallback[0]) snprintf(rdefFallback, sizeof(rdefFallback), "%s", nm);
                            if (!IsGenericShaderName(nm)) AppendRdefTag(rdefTag, sizeof(rdefTag), rdefCnt, nm);
                        }
                    }
                }
                if (rdefTag[0]) {
                    snprintf(out.tag, sizeof(out.tag), "%s", rdefTag);
                } else if (rdefFallback[0]) {
                    snprintf(out.tag, sizeof(out.tag), "%s", rdefFallback);
                }
            } else if (!isPrimary && ch[0] == 'I' && ch[1] == 'S' && ch[2] == 'G' && (ch[3] == 'N' || ch[3] == '1') && cSz >= 8u) {
                uint32_t elCnt = *reinterpret_cast<const uint32_t*>(cd + 0);
                uint32_t elStride = (ch[3] == '1') ? 32u : 24u;
                if (elCnt > 0 && elCnt <= 32) {
                    for (uint32_t i = 0; i < elCnt; ++i) {
                        size_t eOff = 8u + static_cast<size_t>(i) * elStride;
                        if (eOff + 4u > cSz) break;
                        uint32_t nameOff = *reinterpret_cast<const uint32_t*>(cd + eOff);
                        char nm[32] = {};
                        if (IsPrintableAsciiName(cd, cSz, nameOff, nm, sizeof(nm))) {
                            if (StrStartsWithNoCase(nm, "BLENDWEIGHT") || StrStartsWithNoCase(nm, "BLENDINDICES")) out.flags |= 1u;
                            if (StrStartsWithNoCase(nm, "INSTANCE")) out.flags |= 2u;
                        }
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static void InspectGraphicsPsoSafe(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, PsoMeta& meta) {
    __try {
        if (!desc) return;
        meta.isCompute  = false;
        meta.numRTs     = static_cast<uint8_t>(desc->NumRenderTargets > 8 ? 8 : desc->NumRenderTargets);
        meta.rtvFmt0    = (meta.numRTs > 0) ? static_cast<uint8_t>(desc->RTVFormats[0]) : 0;
        meta.dsvFmt     = static_cast<uint8_t>(desc->DSVFormat);
        meta.depthWrite = (desc->DepthStencilState.DepthEnable &&
                           desc->DepthStencilState.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL) ? 1u : 0u;
        meta.cullMode   = static_cast<uint8_t>(desc->RasterizerState.CullMode);
        uint8_t bMask = 0;
        if (desc->BlendState.RenderTarget[0].BlendEnable) bMask |= 1u;
        for (UINT i = 0; i < meta.numRTs; ++i) {
            if (desc->BlendState.RenderTarget[i].BlendEnable) { bMask |= 2u; break; }
        }
        meta.blendEn = bMask;
        meta.vsBytes = static_cast<uint32_t>(desc->VS.BytecodeLength);
        meta.psBytes = static_cast<uint32_t>(desc->PS.BytecodeLength);

        int uvCnt = 0;
        bool hasNorm = false, hasCol = false, hasPos = false;
        if (desc->InputLayout.pInputElementDescs && desc->InputLayout.NumElements > 0) {
            UINT n = desc->InputLayout.NumElements > 32 ? 32 : desc->InputLayout.NumElements;
            for (UINT i = 0; i < n; ++i) {
                const auto& el = desc->InputLayout.pInputElementDescs[i];
                if (el.InputSlotClass == D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA) meta.flags |= 2u;
                if (el.SemanticName) {
                    if (StrStartsWithNoCase(el.SemanticName, "BLENDWEIGHT") || StrStartsWithNoCase(el.SemanticName, "BLENDINDICES")) meta.flags |= 1u;
                    else if (StrStartsWithNoCase(el.SemanticName, "INSTANCE")) meta.flags |= 2u;
                    else if (StrStartsWithNoCase(el.SemanticName, "TEXCOORD")) ++uvCnt;
                    else if (StrStartsWithNoCase(el.SemanticName, "NORMAL") || StrStartsWithNoCase(el.SemanticName, "TANGENT")) hasNorm = true;
                    else if (StrStartsWithNoCase(el.SemanticName, "COLOR")) hasCol = true;
                    else if (StrStartsWithNoCase(el.SemanticName, "POSITION")) hasPos = true;
                }
            }
        }

        if (meta.psBytes > 0) {
            ParseShaderBytecodeSafe(desc->PS.pShaderBytecode, desc->PS.BytecodeLength, meta, true);
            if (meta.vsBytes > 0) ParseShaderBytecodeSafe(desc->VS.pShaderBytecode, desc->VS.BytecodeLength, meta, false);
        } else if (meta.vsBytes > 0) {
            ParseShaderBytecodeSafe(desc->VS.pShaderBytecode, desc->VS.BytecodeLength, meta, true);
        }

        // Fallback tag if RDEF was stripped in shipping DXBC/DXIL
        if (!meta.tag[0]) {
            char fb[48] = {};
            int pos = 0;
            if (!hasPos && desc->InputLayout.NumElements == 0) {
                pos += snprintf(fb + pos, sizeof(fb) - pos, "NO_IA");
            } else {
                if (meta.flags & 1u) pos += snprintf(fb + pos, sizeof(fb) - pos, "%sSKIN", pos ? "+" : "");
                if (meta.flags & 2u) pos += snprintf(fb + pos, sizeof(fb) - pos, "%sINST", pos ? "+" : "");
                if (hasNorm)         pos += snprintf(fb + pos, sizeof(fb) - pos, "%sNRM", pos ? "+" : "");
                if (uvCnt > 0)       pos += snprintf(fb + pos, sizeof(fb) - pos, "%sUV%d", pos ? "+" : "", uvCnt);
                if (hasCol)          pos += snprintf(fb + pos, sizeof(fb) - pos, "%sCOL", pos ? "+" : "");
                if (pos == 0)        pos += snprintf(fb + pos, sizeof(fb) - pos, "POS");
            }
            if (meta.numRTs > 0) {
                snprintf(fb + pos, sizeof(fb) - pos, "/%s", ShortDxgiFmt(meta.rtvFmt0));
            } else if (meta.dsvFmt != 0) {
                snprintf(fb + pos, sizeof(fb) - pos, "/%s", ShortDxgiFmt(meta.dsvFmt));
            }
            snprintf(meta.tag, sizeof(meta.tag), "%s", fb);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

static void InspectComputePsoSafe(const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, PsoMeta& meta) {
    __try {
        if (!desc) return;
        meta.isCompute = true;
        meta.psBytes   = static_cast<uint32_t>(desc->CS.BytecodeLength);
        if (meta.psBytes > 0) {
            ParseShaderBytecodeSafe(desc->CS.pShaderBytecode, desc->CS.BytecodeLength, meta, true);
        }
        if (!meta.tag[0]) {
            snprintf(meta.tag, sizeof(meta.tag), "%s", (meta.flags & 4u) ? "CS_SM6" : "CS_SM5");
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

template <typename T>
struct alignas(void*) PsoStreamSubobj {
    D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
    T inner;
};

static size_t AlignUpPtr(size_t sz) {
    return (sz + sizeof(void*) - 1u) & ~(sizeof(void*) - 1u);
}

static void InspectStreamPsoSafe(const D3D12_PIPELINE_STATE_STREAM_DESC* desc, PsoMeta& meta) {
    __try {
        if (!desc || !desc->pPipelineStateSubobjectStream || desc->SizeInBytes < 8 || desc->SizeInBytes > 65536) return;
        const uint8_t* base = reinterpret_cast<const uint8_t*>(desc->pPipelineStateSubobjectStream);
        size_t sz = desc->SizeInBytes;
        size_t off = 0;

        meta.cullMode = static_cast<uint8_t>(D3D12_CULL_MODE_BACK); // DX12 stream default when RASTERIZER omitted
        D3D12_SHADER_BYTECODE vsBc = {}, psBc = {}, csBc = {};
        D3D12_INPUT_LAYOUT_DESC ilDesc = {};
        bool hasBlend = false;
        D3D12_BLEND_DESC blendDesc = {};

        while (off + sizeof(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE) <= sz) {
            auto stype = *reinterpret_cast<const D3D12_PIPELINE_STATE_SUBOBJECT_TYPE*>(base + off);
            size_t step = 0;
            switch (stype) {
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<ID3D12RootSignature*>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_SHADER_BYTECODE>));
                    if (off + step <= sz) vsBc = reinterpret_cast<const PsoStreamSubobj<D3D12_SHADER_BYTECODE>*>(base + off)->inner;
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_SHADER_BYTECODE>));
                    if (off + step <= sz) psBc = reinterpret_cast<const PsoStreamSubobj<D3D12_SHADER_BYTECODE>*>(base + off)->inner;
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DS:
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_HS:
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_GS:
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS:
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_SHADER_BYTECODE>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_SHADER_BYTECODE>));
                    if (off + step <= sz) csBc = reinterpret_cast<const PsoStreamSubobj<D3D12_SHADER_BYTECODE>*>(base + off)->inner;
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_STREAM_OUTPUT:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_STREAM_OUTPUT_DESC>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_BLEND_DESC>));
                    if (off + step <= sz) {
                        blendDesc = reinterpret_cast<const PsoStreamSubobj<D3D12_BLEND_DESC>*>(base + off)->inner;
                        hasBlend = true;
                    }
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<UINT>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_RASTERIZER_DESC>));
                    if (off + step <= sz) meta.cullMode = static_cast<uint8_t>(reinterpret_cast<const PsoStreamSubobj<D3D12_RASTERIZER_DESC>*>(base + off)->inner.CullMode);
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER1:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_RASTERIZER_DESC1>));
                    if (off + step <= sz) meta.cullMode = static_cast<uint8_t>(reinterpret_cast<const PsoStreamSubobj<D3D12_RASTERIZER_DESC1>*>(base + off)->inner.CullMode);
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER2:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_RASTERIZER_DESC2>));
                    if (off + step <= sz) meta.cullMode = static_cast<uint8_t>(reinterpret_cast<const PsoStreamSubobj<D3D12_RASTERIZER_DESC2>*>(base + off)->inner.CullMode);
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_DEPTH_STENCIL_DESC>));
                    if (off + step <= sz) {
                        const auto& ds = reinterpret_cast<const PsoStreamSubobj<D3D12_DEPTH_STENCIL_DESC>*>(base + off)->inner;
                        meta.depthWrite = (ds.DepthEnable && ds.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL) ? 1u : 0u;
                    }
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_DEPTH_STENCIL_DESC1>));
                    if (off + step <= sz) {
                        const auto& ds = reinterpret_cast<const PsoStreamSubobj<D3D12_DEPTH_STENCIL_DESC1>*>(base + off)->inner;
                        meta.depthWrite = (ds.DepthEnable && ds.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL) ? 1u : 0u;
                    }
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL2:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_DEPTH_STENCIL_DESC2>));
                    if (off + step <= sz) {
                        const auto& ds = reinterpret_cast<const PsoStreamSubobj<D3D12_DEPTH_STENCIL_DESC2>*>(base + off)->inner;
                        meta.depthWrite = (ds.DepthEnable && ds.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL) ? 1u : 0u;
                    }
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_INPUT_LAYOUT_DESC>));
                    if (off + step <= sz) ilDesc = reinterpret_cast<const PsoStreamSubobj<D3D12_INPUT_LAYOUT_DESC>*>(base + off)->inner;
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_IB_STRIP_CUT_VALUE:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_INDEX_BUFFER_STRIP_CUT_VALUE>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_PRIMITIVE_TOPOLOGY_TYPE>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_RT_FORMAT_ARRAY>));
                    if (off + step <= sz) {
                        const auto& rtf = reinterpret_cast<const PsoStreamSubobj<D3D12_RT_FORMAT_ARRAY>*>(base + off)->inner;
                        meta.numRTs  = static_cast<uint8_t>(rtf.NumRenderTargets > 8 ? 8 : rtf.NumRenderTargets);
                        meta.rtvFmt0 = (meta.numRTs > 0) ? static_cast<uint8_t>(rtf.RTFormats[0]) : 0;
                    }
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<DXGI_FORMAT>));
                    if (off + step <= sz) meta.dsvFmt = static_cast<uint8_t>(reinterpret_cast<const PsoStreamSubobj<DXGI_FORMAT>*>(base + off)->inner);
                    break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<DXGI_SAMPLE_DESC>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_NODE_MASK:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<UINT>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CACHED_PSO:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_CACHED_PIPELINE_STATE>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_FLAGS:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_PIPELINE_STATE_FLAGS>)); break;
                case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VIEW_INSTANCING:
                    step = AlignUpPtr(sizeof(PsoStreamSubobj<D3D12_VIEW_INSTANCING_DESC>)); break;
                default:
                    break; // Unknown future subobject -> stop walking safely, keep parsed fields!
            }
            if (step == 0 || off + step > sz) break;
            off += step;
        }

        if (csBc.BytecodeLength > 0 && csBc.pShaderBytecode) {
            meta.isCompute = true;
            meta.psBytes   = static_cast<uint32_t>(csBc.BytecodeLength);
            ParseShaderBytecodeSafe(csBc.pShaderBytecode, csBc.BytecodeLength, meta, true);
            if (!meta.tag[0]) snprintf(meta.tag, sizeof(meta.tag), "%s", (meta.flags & 4u) ? "CS_SM6" : "CS_SM5");
            return;
        }

        meta.isCompute = false;
        meta.vsBytes   = static_cast<uint32_t>(vsBc.BytecodeLength);
        meta.psBytes   = static_cast<uint32_t>(psBc.BytecodeLength);
        if (hasBlend) {
            uint8_t bMask = 0;
            if (blendDesc.RenderTarget[0].BlendEnable) bMask |= 1u;
            UINT checkN = (meta.numRTs > 0) ? meta.numRTs : 1u;
            for (UINT i = 0; i < checkN && i < 8u; ++i) {
                if (blendDesc.RenderTarget[i].BlendEnable) { bMask |= 2u; break; }
            }
            meta.blendEn = bMask;
        }

        int uvCnt = 0;
        bool hasNorm = false, hasCol = false, hasPos = false;
        if (ilDesc.pInputElementDescs && ilDesc.NumElements > 0) {
            UINT n = ilDesc.NumElements > 32 ? 32 : ilDesc.NumElements;
            for (UINT i = 0; i < n; ++i) {
                const auto& el = ilDesc.pInputElementDescs[i];
                if (el.InputSlotClass == D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA) meta.flags |= 2u;
                if (el.SemanticName) {
                    if (StrStartsWithNoCase(el.SemanticName, "BLENDWEIGHT") || StrStartsWithNoCase(el.SemanticName, "BLENDINDICES")) meta.flags |= 1u;
                    else if (StrStartsWithNoCase(el.SemanticName, "INSTANCE")) meta.flags |= 2u;
                    else if (StrStartsWithNoCase(el.SemanticName, "TEXCOORD")) ++uvCnt;
                    else if (StrStartsWithNoCase(el.SemanticName, "NORMAL") || StrStartsWithNoCase(el.SemanticName, "TANGENT")) hasNorm = true;
                    else if (StrStartsWithNoCase(el.SemanticName, "COLOR")) hasCol = true;
                    else if (StrStartsWithNoCase(el.SemanticName, "POSITION")) hasPos = true;
                }
            }
        }

        if (meta.psBytes > 0 && psBc.pShaderBytecode) {
            ParseShaderBytecodeSafe(psBc.pShaderBytecode, psBc.BytecodeLength, meta, true);
            if (meta.vsBytes > 0 && vsBc.pShaderBytecode) ParseShaderBytecodeSafe(vsBc.pShaderBytecode, vsBc.BytecodeLength, meta, false);
        } else if (meta.vsBytes > 0 && vsBc.pShaderBytecode) {
            ParseShaderBytecodeSafe(vsBc.pShaderBytecode, vsBc.BytecodeLength, meta, true);
        }

        if (!meta.tag[0]) {
            char fb[48] = {};
            int pos = 0;
            if (!hasPos && ilDesc.NumElements == 0) {
                pos += snprintf(fb + pos, sizeof(fb) - pos, "NO_IA");
            } else {
                if (meta.flags & 1u) pos += snprintf(fb + pos, sizeof(fb) - pos, "%sSKIN", pos ? "+" : "");
                if (meta.flags & 2u) pos += snprintf(fb + pos, sizeof(fb) - pos, "%sINST", pos ? "+" : "");
                if (hasNorm)         pos += snprintf(fb + pos, sizeof(fb) - pos, "%sNRM", pos ? "+" : "");
                if (uvCnt > 0)       pos += snprintf(fb + pos, sizeof(fb) - pos, "%sUV%d", pos ? "+" : "", uvCnt);
                if (hasCol)          pos += snprintf(fb + pos, sizeof(fb) - pos, "%sCOL", pos ? "+" : "");
                if (pos == 0)        pos += snprintf(fb + pos, sizeof(fb) - pos, "POS");
            }
            if (meta.numRTs > 0) {
                snprintf(fb + pos, sizeof(fb) - pos, "/%s", ShortDxgiFmt(meta.rtvFmt0));
            } else if (meta.dsvFmt != 0) {
                snprintf(fb + pos, sizeof(fb) - pos, "/%s", ShortDxgiFmt(meta.dsvFmt));
            }
            snprintf(meta.tag, sizeof(meta.tag), "%s", fb);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// =========================================================================
// 1-Frame Deep Per-CommandList + Per-PSO GPU Pass Profiler (Zero normal overhead!)
// Interleaves GPU timestamps around EVERY command list AND per-PSO/RT/Grid span!
// =========================================================================
constexpr int kMaxTrackedCmdLists = 64;
constexpr int kMaxDeepEntries     = 24;
constexpr int kMaxDeepTs          = 48;
constexpr int kMaxIntraTs         = 2000; // Intra-list PSO/VP/Grid timestamps (slots 48..2047 = 16 KB!)
constexpr int kTotalDeepTs        = kMaxDeepTs + kMaxIntraTs;
constexpr int kMaxVpsPerList      = 12;

enum class DeepState : int { Idle = 0, Armed = 1, Capturing = 2, PendingResolve = 3 };
std::atomic<int> g_deepState{ (int)DeepState::Idle };
std::atomic<bool> g_deepAcceptIntra{ false };

struct DeepVpStamp {
    ID3D12GraphicsCommandList* cmd = nullptr;
    ID3D12PipelineState* pso = nullptr;
    uint16_t tsIdx = 0;
    uint16_t w = 0;
    uint16_t h = 0;
    uint8_t  phase = 0; // 0=Graphics(Draw/Indirect), 1=Compute(Dispatch)
    uint8_t  omNumRts = 0;
    uint8_t  omHasDsv = 0;
    uint8_t  _pad = 0;
    uint32_t draws = 0;
    uint32_t indirects = 0;
    uint32_t dispatches = 0;
    uint32_t gx = 0;
    uint32_t gy = 0;
    uint32_t gz = 0;
};

struct CmdListStats {
    ID3D12GraphicsCommandList* ptr = nullptr;
    ID3D12PipelineState* curPso = nullptr;
    uint32_t draws = 0;
    uint32_t indirects = 0;
    uint32_t dispatches = 0;
    uint32_t preDraws = 0;
    uint32_t preIndirects = 0;
    uint32_t preDispatches = 0;
    int      vpCount = 0;
    uint16_t vpW[kMaxVpsPerList] = {};
    uint16_t vpH[kMaxVpsPerList] = {};
    uint16_t lastVpW = 0;
    uint16_t lastVpH = 0;
    uint8_t  lastPhase = 0;
    uint8_t  curOmNumRts = 0;
    uint8_t  curOmHasDsv = 0;
    int      lastStampIdx = -1;
};

struct DeepListEntry {
    ID3D12GraphicsCommandList* cmd = nullptr;
    uint16_t batchIdx = 0;
    uint16_t listIdx = 0;
    uint16_t tsStart = 0;
    uint16_t tsEnd = 0;
    uint32_t draws = 0;
    uint32_t indirects = 0;
    uint32_t dispatches = 0;
    uint32_t preDraws = 0;
    uint32_t preIndirects = 0;
    uint32_t preDispatches = 0;
    int      vpCount = 0;
    uint16_t vpW[kMaxVpsPerList] = {};
    uint16_t vpH[kMaxVpsPerList] = {};
};

std::mutex    g_cmdTrackMutex;
CmdListStats  g_cmdTrack[kMaxTrackedCmdLists] = {};
DeepListEntry g_deepEntries[kMaxDeepEntries] = {};
DeepVpStamp   g_deepVpStamps[kMaxIntraTs] = {};
int           g_deepVpStampCount = 0;
int           g_deepEntryCount = 0;
int           g_deepBatchIdx = 0;
int           g_deepTsUsed = 0;
uint64_t      g_deepResolveFence = 0;
char          g_deepReason[64] = {};
float         g_deepSnapFps = 0.0f;
float         g_deepSnapGpuMs = 0.0f;
float         g_deepSnapCpuMs = 0.0f;
float         g_deepSnapScale = 0.0f;
uint32_t      g_deepPsoBefore = 0;
uint32_t      g_deepPsoDelta = 0;

bool          g_baselineProfileDone = false;
int           g_gameplayStableCounter = 0;
int           g_dropStreakFrames = 0;
int           g_dropProfilesLogged = 0;
uint64_t      g_lastDropProfileTickMs = 0;

static CmdListStats* FindOrAddCmdTrackLocked(ID3D12GraphicsCommandList* cmd) {
    int freeIdx = -1;
    for (int i = 0; i < kMaxTrackedCmdLists; ++i) {
        if (g_cmdTrack[i].ptr == cmd) return &g_cmdTrack[i];
        if (freeIdx < 0 && g_cmdTrack[i].ptr == nullptr) freeIdx = i;
    }
    if (freeIdx >= 0) {
        g_cmdTrack[freeIdx] = {};
        g_cmdTrack[freeIdx].ptr = cmd;
        return &g_cmdTrack[freeIdx];
    }
    return nullptr;
}

static void AddUniqueVp(uint16_t* ws, uint16_t* hs, int& cnt, uint16_t w, uint16_t h) {
    if (w == 0 || h == 0) return;
    for (int i = 0; i < cnt; ++i) {
        if (ws[i] == w && hs[i] == h) return;
    }
    if (cnt < kMaxVpsPerList) {
        ws[cnt] = w;
        hs[cnt] = h;
        ++cnt;
    }
}

static void RequestDeepProfile(const char* reason) {
    int expected = (int)DeepState::Idle;
    if (g_deepState.compare_exchange_strong(expected, (int)DeepState::Armed)) {
        snprintf(g_deepReason, sizeof(g_deepReason), "%s", reason);
    }
}

// Toast message for hotkey feedback
char          g_toastText[160] = {};
uint64_t      g_toastExpireMs = 0;

void ShowToast(const char* fmt, ...) {
    va_list a; va_start(a, fmt);
    vsnprintf(g_toastText, sizeof(g_toastText), fmt, a);
    va_end(a);
    g_toastExpireMs = GetTickCount64() + 3000;
}

// =========================================================================
// DX12 HUD + Non-Stalling GPU Timestamp Profiler + Pre-recorded Deep Queries
// =========================================================================
constexpr uint32_t kNumFramesInFlight = 4;
constexpr uint32_t kMaxBackBuffers    = 8;
constexpr uint32_t kMaxHudVerts       = 4800; // 800 quads/chars per frame

struct HudVertex {
    float x, y;
    float u, v;
    float r, g, b, a;
};

struct Dx12Hud {
    bool initialized = false;
    bool failed = false;
    bool fontUploaded = false;

    DXGI_FORMAT rtvFormat = DXGI_FORMAT_UNKNOWN;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bufferCount = 0;

    ID3D12DescriptorHeap* rtvHeap = nullptr;
    uint32_t rtvDescSize = 0;
    ID3D12Resource* backBuffers[kMaxBackBuffers] = {};

    ID3D12DescriptorHeap* srvHeap = nullptr;
    ID3D12RootSignature* rootSig = nullptr;
    ID3D12PipelineState* pso = nullptr;

    ID3D12Resource* fontTex = nullptr;
    ID3D12Resource* fontUpload = nullptr;

    ID3D12Resource* vbUpload = nullptr;
    HudVertex* vbMapped = nullptr;

    ID3D12CommandAllocator* allocs[kNumFramesInFlight] = {};
    ID3D12GraphicsCommandList* cmdList = nullptr;

    ID3D12CommandAllocator* tsStartAllocs[kNumFramesInFlight] = {};
    ID3D12GraphicsCommandList* tsStartCmdList = nullptr;

    ID3D12Fence* fence = nullptr;
    HANDLE fenceEvent = nullptr;
    uint64_t fenceCounter = 0;
    uint64_t slotFenceVal[kNumFramesInFlight] = {};
    bool slotHasTs[kNumFramesInFlight] = {};

    // Per-frame active GPU timestamp query heap
    ID3D12QueryHeap* tsHeap = nullptr;
    ID3D12Resource* tsReadback = nullptr;
    uint64_t* tsMapped = nullptr;

    // Pre-recorded per-command-list deep timestamp query heap (48 timestamps!)
    ID3D12QueryHeap* deepTsHeap = nullptr;
    ID3D12Resource* deepTsReadback = nullptr;
    uint64_t* deepTsMapped = nullptr;
    ID3D12CommandAllocator* deepAlloc = nullptr;
    ID3D12GraphicsCommandList* deepTsCmd[kMaxDeepTs] = {};
    bool deepReady = false;

    // Non-stalling 4x4 backbuffer white-flash readback probes (32 KB total)
    ID3D12Resource* flashReadback = nullptr;
    uint8_t* flashMapped = nullptr;
    FlashSlotMeta flashMeta[kNumFramesInFlight] = {};
    bool flashReady = false;

    void WaitForGpuIdle() {
        if (!fence || !g_presentQueue) return;
        uint64_t val = ++fenceCounter;
        g_presentQueue->Signal(fence, val);
        if (fence->GetCompletedValue() < val) {
            fence->SetEventOnCompletion(val, fenceEvent);
            WaitForSingleObject(fenceEvent, 2000);
        }
    }

    void ReleaseBackBuffers() {
        WaitForGpuIdle();
        for (uint32_t i = 0; i < kMaxBackBuffers; ++i) {
            if (backBuffers[i]) { backBuffers[i]->Release(); backBuffers[i] = nullptr; }
        }
        bufferCount = 0;
    }

    void Shutdown() {
        ReleaseBackBuffers();
        for (int i = 0; i < kMaxDeepTs; ++i) {
            if (deepTsCmd[i]) { deepTsCmd[i]->Release(); deepTsCmd[i] = nullptr; }
        }
        if (deepAlloc) { deepAlloc->Release(); deepAlloc = nullptr; }
        if (deepTsReadback) { deepTsReadback->Unmap(0, nullptr); deepTsReadback->Release(); deepTsReadback = nullptr; deepTsMapped = nullptr; }
        if (deepTsHeap) { deepTsHeap->Release(); deepTsHeap = nullptr; }
        deepReady = false;

        if (flashReadback) { flashReadback->Unmap(0, nullptr); flashReadback->Release(); flashReadback = nullptr; flashMapped = nullptr; }
        flashReady = false;

        if (tsReadback) { tsReadback->Unmap(0, nullptr); tsReadback->Release(); tsReadback = nullptr; tsMapped = nullptr; }
        if (tsHeap) { tsHeap->Release(); tsHeap = nullptr; }
        if (vbUpload) { vbUpload->Unmap(0, nullptr); vbUpload->Release(); vbUpload = nullptr; vbMapped = nullptr; }
        if (fontUpload) { fontUpload->Release(); fontUpload = nullptr; }
        if (fontTex) { fontTex->Release(); fontTex = nullptr; }
        if (pso) { pso->Release(); pso = nullptr; }
        if (rootSig) { rootSig->Release(); rootSig = nullptr; }
        if (srvHeap) { srvHeap->Release(); srvHeap = nullptr; }
        if (rtvHeap) { rtvHeap->Release(); rtvHeap = nullptr; }
        if (cmdList) { cmdList->Release(); cmdList = nullptr; }
        if (tsStartCmdList) { tsStartCmdList->Release(); tsStartCmdList = nullptr; }
        for (uint32_t i = 0; i < kNumFramesInFlight; ++i) {
            if (allocs[i]) { allocs[i]->Release(); allocs[i] = nullptr; }
            if (tsStartAllocs[i]) { tsStartAllocs[i]->Release(); tsStartAllocs[i] = nullptr; }
        }
        if (fence) { fence->Release(); fence = nullptr; }
        if (fenceEvent) { CloseHandle(fenceEvent); fenceEvent = nullptr; }
        initialized = false;
        fontUploaded = false;
    }

    bool EnsureBackBuffers(IDXGISwapChain* sc) {
        if (bufferCount > 0) return true;
        DXGI_SWAP_CHAIN_DESC desc = {};
        if (FAILED(sc->GetDesc(&desc))) return false;
        width = desc.BufferDesc.Width;
        height = desc.BufferDesc.Height;
        bufferCount = std::min<uint32_t>(desc.BufferCount, kMaxBackBuffers);
        g_stats.outWidth = width;
        g_stats.outHeight = height;

        D3D12_CPU_DESCRIPTOR_HANDLE h = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        for (uint32_t i = 0; i < bufferCount; ++i) {
            if (FAILED(sc->GetBuffer(i, IID_PPV_ARGS(&backBuffers[i])))) return false;
            D3D12_RESOURCE_DESC rdesc = backBuffers[i]->GetDesc();
            if (i == 0) rtvFormat = rdesc.Format;
            D3D12_RENDER_TARGET_VIEW_DESC rtvd = {};
            rtvd.Format = rdesc.Format;
            rtvd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            g_device->CreateRenderTargetView(backBuffers[i], &rtvd, h);
            h.ptr += rtvDescSize;
        }
        return true;
    }

    bool Init(IDXGISwapChain* sc) {
        if (initialized || failed || !g_device || !g_presentQueue) return initialized;

        if (g_gpuFreq == 0) {
            g_presentQueue->GetTimestampFrequency(&g_gpuFreq);
        }
        if (!g_adapter3 && g_factory4 && g_device) {
            LUID luid = g_device->GetAdapterLuid();
            g_factory4->EnumAdapterByLuid(luid, IID_PPV_ARGS(&g_adapter3));
        }

        if (FAILED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) { failed = true; return false; }
        fenceEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);

        D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
        rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        rtvDesc.NumDescriptors = kMaxBackBuffers;
        if (FAILED(g_device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&rtvHeap)))) { failed = true; return false; }
        rtvDescSize = g_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

        if (!EnsureBackBuffers(sc)) { failed = true; return false; }

        D3D12_DESCRIPTOR_HEAP_DESC srvDesc = {};
        srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        srvDesc.NumDescriptors = 1;
        srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(g_device->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&srvHeap)))) { failed = true; return false; }

        // Per-frame timestamp query heap & readback
        D3D12_QUERY_HEAP_DESC qhDesc = {};
        qhDesc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        qhDesc.Count = kNumFramesInFlight * 2;
        if (SUCCEEDED(g_device->CreateQueryHeap(&qhDesc, IID_PPV_ARGS(&tsHeap)))) {
            D3D12_HEAP_PROPERTIES rbHeap = { D3D12_HEAP_TYPE_READBACK };
            D3D12_RESOURCE_DESC rbDesc = {};
            rbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rbDesc.Width = kNumFramesInFlight * 2 * sizeof(uint64_t);
            rbDesc.Height = 1; rbDesc.DepthOrArraySize = 1; rbDesc.MipLevels = 1;
            rbDesc.SampleDesc.Count = 1; rbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (SUCCEEDED(g_device->CreateCommittedResource(&rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tsReadback)))) {
                D3D12_RANGE rr = { 0, (SIZE_T)rbDesc.Width };
                tsReadback->Map(0, &rr, reinterpret_cast<void**>(&tsMapped));
            }
        }

        // Deep per-command-list + intra-list viewport timestamp query heap (256 timestamps total!)
        D3D12_QUERY_HEAP_DESC dqh = {};
        dqh.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        dqh.Count = kTotalDeepTs;
        if (SUCCEEDED(g_device->CreateQueryHeap(&dqh, IID_PPV_ARGS(&deepTsHeap))) &&
            SUCCEEDED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&deepAlloc)))) {
            D3D12_HEAP_PROPERTIES rbHeap = { D3D12_HEAP_TYPE_READBACK };
            D3D12_RESOURCE_DESC rbDesc = {};
            rbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rbDesc.Width = kTotalDeepTs * sizeof(uint64_t);
            rbDesc.Height = 1; rbDesc.DepthOrArraySize = 1; rbDesc.MipLevels = 1;
            rbDesc.SampleDesc.Count = 1; rbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (SUCCEEDED(g_device->CreateCommittedResource(&rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&deepTsReadback)))) {
                D3D12_RANGE rr = { 0, (SIZE_T)rbDesc.Width };
                deepTsReadback->Map(0, &rr, reinterpret_cast<void**>(&deepTsMapped));
                bool allOk = true;
                for (int k = 0; k < kMaxDeepTs; ++k) {
                    if (FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, deepAlloc, nullptr, IID_PPV_ARGS(&deepTsCmd[k])))) {
                        allOk = false;
                        break;
                    }
                    deepTsCmd[k]->EndQuery(deepTsHeap, D3D12_QUERY_TYPE_TIMESTAMP, k);
                    deepTsCmd[k]->Close();
                }
                deepReady = allOk && (deepTsMapped != nullptr);
            }
        }

        // White-flash 4x4 backbuffer probe readback buffer (4 slots x 16 probes x 512B = 32 KB)
        {
            D3D12_HEAP_PROPERTIES rbHeap = { D3D12_HEAP_TYPE_READBACK };
            D3D12_RESOURCE_DESC rbDesc = {};
            rbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            rbDesc.Width = kNumFramesInFlight * kFlashSlotBytes;
            rbDesc.Height = 1; rbDesc.DepthOrArraySize = 1; rbDesc.MipLevels = 1;
            rbDesc.SampleDesc.Count = 1; rbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (SUCCEEDED(g_device->CreateCommittedResource(&rbHeap, D3D12_HEAP_FLAG_NONE, &rbDesc,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&flashReadback)))) {
                D3D12_RANGE rr = { 0, (SIZE_T)rbDesc.Width };
                if (SUCCEEDED(flashReadback->Map(0, &rr, reinterpret_cast<void**>(&flashMapped))) && flashMapped) {
                    flashReady = true;
                }
            }
        }

        // Command allocators & lists
        for (uint32_t i = 0; i < kNumFramesInFlight; ++i) {
            if (FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocs[i])))) { failed = true; return false; }
            if (FAILED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&tsStartAllocs[i])))) { failed = true; return false; }
        }
        if (FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocs[0], nullptr, IID_PPV_ARGS(&cmdList)))) { failed = true; return false; }
        cmdList->Close();
        if (FAILED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, tsStartAllocs[0], nullptr, IID_PPV_ARGS(&tsStartCmdList)))) { failed = true; return false; }
        tsStartCmdList->Close();

        // Compile tiny HLSL HUD shaders
        HMODULE hComp = LoadLibraryA("d3dcompiler_47.dll");
        auto fnCompile = hComp ? reinterpret_cast<FnD3DCompile>(GetProcAddress(hComp, "D3DCompile")) : nullptr;
        if (!fnCompile) {
            initialized = true;
            return true;
        }

        static const char* kHudHLSL = R"(
            struct VSIn { float2 pos : POSITION; float2 uv : TEXCOORD0; float4 col : COLOR0; };
            struct PSIn { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; float4 col : COLOR0; };
            PSIn VSMain(VSIn i) { PSIn o; o.pos = float4(i.pos, 0.0, 1.0); o.uv = i.uv; o.col = i.col; return o; }
            Texture2D<float> gFont : register(t0);
            SamplerState gSamp : register(s0);
            float4 PSMain(PSIn i) : SV_TARGET { return float4(i.col.rgb, i.col.a * gFont.Sample(gSamp, i.uv)); }
        )";

        ID3DBlob* vsBlob = nullptr;
        ID3DBlob* psBlob = nullptr;
        ID3DBlob* errBlob = nullptr;
        HRESULT hr1 = fnCompile(kHudHLSL, strlen(kHudHLSL), "hud.hlsl", nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &vsBlob, &errBlob);
        if (errBlob) { errBlob->Release(); errBlob = nullptr; }
        HRESULT hr2 = fnCompile(kHudHLSL, strlen(kHudHLSL), "hud.hlsl", nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &psBlob, &errBlob);
        if (errBlob) { errBlob->Release(); errBlob = nullptr; }

        if (FAILED(hr1) || FAILED(hr2) || !vsBlob || !psBlob) {
            if (vsBlob) vsBlob->Release();
            if (psBlob) psBlob->Release();
            initialized = true;
            return true;
        }

        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;

        D3D12_ROOT_PARAMETER param = {};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges = &range;
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC samp = {};
        samp.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        samp.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samp.MaxLOD = D3D12_FLOAT32_MAX;
        samp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsDesc = {};
        rsDesc.NumParameters = 1;
        rsDesc.pParameters = &param;
        rsDesc.NumStaticSamplers = 1;
        rsDesc.pStaticSamplers = &samp;
        rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ID3DBlob* rsBlob = nullptr;
        HMODULE hD3D12 = GetModuleHandleA("d3d12.dll");
        auto fnSer = g_origSerializeRS ? g_origSerializeRS :
            (hD3D12 ? reinterpret_cast<FnD3D12SerializeRS>(GetProcAddress(hD3D12, "D3D12SerializeRootSignature")) : nullptr);
        if (fnSer && SUCCEEDED(fnSer(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &errBlob))) {
            g_device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&rootSig));
            rsBlob->Release();
        }
        if (errBlob) errBlob->Release();

        if (rootSig) {
            D3D12_INPUT_ELEMENT_DESC il[3] = {
                { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 8,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
                { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
            };
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
            pd.pRootSignature = rootSig;
            pd.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
            pd.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
            pd.InputLayout = { il, 3 };
            pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pd.NumRenderTargets = 1;
            pd.RTVFormats[0] = rtvFormat;
            pd.SampleDesc.Count = 1;
            pd.SampleMask = UINT_MAX;
            pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            pd.BlendState.RenderTarget[0].BlendEnable = TRUE;
            pd.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
            pd.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            pd.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
            pd.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
            pd.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
            pd.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
            pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

            if (g_origCreateGraphicsPSO)
                g_origCreateGraphicsPSO(g_device, &pd, IID_PPV_ARGS(&pso));
            else
                g_device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        }
        vsBlob->Release();
        psBlob->Release();

        // Font atlas texture: 128 x 48 R8_UNORM
        D3D12_HEAP_PROPERTIES defHeap = { D3D12_HEAP_TYPE_DEFAULT };
        D3D12_RESOURCE_DESC texDesc = {};
        texDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        texDesc.Width = 128; texDesc.Height = 48; texDesc.DepthOrArraySize = 1; texDesc.MipLevels = 1;
        texDesc.Format = DXGI_FORMAT_R8_UNORM; texDesc.SampleDesc.Count = 1;
        if (SUCCEEDED(g_device->CreateCommittedResource(&defHeap, D3D12_HEAP_FLAG_NONE, &texDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&fontTex)))) {
            D3D12_HEAP_PROPERTIES upHeap = { D3D12_HEAP_TYPE_UPLOAD };
            D3D12_RESOURCE_DESC upDesc = {};
            upDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            upDesc.Width = 256 * 48; upDesc.Height = 1; upDesc.DepthOrArraySize = 1; upDesc.MipLevels = 1;
            upDesc.SampleDesc.Count = 1; upDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (SUCCEEDED(g_device->CreateCommittedResource(&upHeap, D3D12_HEAP_FLAG_NONE, &upDesc,
                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&fontUpload)))) {
                uint8_t* ptr = nullptr;
                D3D12_RANGE wr = { 0, 0 };
                if (SUCCEEDED(fontUpload->Map(0, &wr, reinterpret_cast<void**>(&ptr)))) {
                    memset(ptr, 0, 256 * 48);
                    for (int ch = 0; ch < 96; ++ch) {
                        int cx = (ch % 16) * 8;
                        int cy = (ch / 16) * 8;
                        for (int y = 0; y < 8; ++y) {
                            uint8_t bits = kFont8x8[ch][y];
                            for (int x = 0; x < 8; ++x) {
                                ptr[(cy + y) * 256 + (cx + x)] = (bits & (0x80 >> x)) ? 255 : 0;
                            }
                        }
                    }
                    fontUpload->Unmap(0, nullptr);
                }
            }
            D3D12_SHADER_RESOURCE_VIEW_DESC srvd = {};
            srvd.Format = DXGI_FORMAT_R8_UNORM;
            srvd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srvd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srvd.Texture2D.MipLevels = 1;
            g_device->CreateShaderResourceView(fontTex, &srvd, srvHeap->GetCPUDescriptorHandleForHeapStart());
        }

        // Dynamic vertex buffer
        D3D12_HEAP_PROPERTIES upHeap = { D3D12_HEAP_TYPE_UPLOAD };
        D3D12_RESOURCE_DESC vbDesc = {};
        vbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        vbDesc.Width = kNumFramesInFlight * kMaxHudVerts * sizeof(HudVertex);
        vbDesc.Height = 1; vbDesc.DepthOrArraySize = 1; vbDesc.MipLevels = 1;
        vbDesc.SampleDesc.Count = 1; vbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (SUCCEEDED(g_device->CreateCommittedResource(&upHeap, D3D12_HEAP_FLAG_NONE, &vbDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&vbUpload)))) {
            D3D12_RANGE wr = { 0, 0 };
            vbUpload->Map(0, &wr, reinterpret_cast<void**>(&vbMapped));
        }

        initialized = true;
        LogInfo("DX12 Ready: %ux%u (buffers=%u fmt=%d gpuFreq=%lluHz deepProfiler=%d flashDetector=%d)",
            width, height, bufferCount, (int)rtvFormat, (unsigned long long)g_gpuFreq,
            deepReady ? 1 : 0, flashReady ? 1 : 0);
        return true;
    }

    void PushQuad(HudVertex* out, uint32_t& vcnt, float px, float py, float pw, float ph,
                  float u0, float v0, float u1, float v1, float r, float g, float b, float a) {
        if (vcnt + 6 > kMaxHudVerts || width == 0 || height == 0) return;
        float x0 = (px / width) * 2.0f - 1.0f;
        float x1 = ((px + pw) / width) * 2.0f - 1.0f;
        float y0 = 1.0f - (py / height) * 2.0f;
        float y1 = 1.0f - ((py + ph) / height) * 2.0f;
        HudVertex* v = out + vcnt;
        v[0] = { x0, y0, u0, v0, r, g, b, a };
        v[1] = { x1, y0, u1, v0, r, g, b, a };
        v[2] = { x1, y1, u1, v1, r, g, b, a };
        v[3] = { x0, y0, u0, v0, r, g, b, a };
        v[4] = { x1, y1, u1, v1, r, g, b, a };
        v[5] = { x0, y1, u0, v1, r, g, b, a };
        vcnt += 6;
    }

    void PushRect(HudVertex* out, uint32_t& vcnt, float px, float py, float pw, float ph,
                  float r, float g, float b, float a) {
        float u0 = (15 * 8 + 2.0f) / 128.0f;
        float v0 = (5 * 8 + 2.0f) / 48.0f;
        float u1 = (15 * 8 + 6.0f) / 128.0f;
        float v1 = (5 * 8 + 6.0f) / 48.0f;
        PushQuad(out, vcnt, px, py, pw, ph, u0, v0, u1, v1, r, g, b, a);
    }

    void PushText(HudVertex* out, uint32_t& vcnt, float px, float py, float scale,
                  const char* text, float r, float g, float b, float a = 1.0f) {
        float adv = 8.0f * scale;
        for (const char* p = text; *p; ++p) {
            unsigned char c = static_cast<unsigned char>(*p);
            if (c < 32 || c > 126) { px += adv; continue; }
            int idx = c - 32;
            int col = idx % 16;
            int row = idx / 16;
            float u0 = (col * 8.0f) / 128.0f;
            float v0 = (row * 8.0f) / 48.0f;
            float u1 = ((col + 1) * 8.0f) / 128.0f;
            float v1 = ((row + 1) * 8.0f) / 48.0f;
            PushQuad(out, vcnt, px, py, adv, adv, u0, v0, u1, v1, r, g, b, a);
            px += adv;
        }
    }

    void PushTextSeg(HudVertex* out, uint32_t& vcnt, float& px, float py, float scale,
                     const char* text, float r, float g, float b, float a = 1.0f) {
        PushText(out, vcnt, px, py, scale, text, r, g, b, a);
        px += static_cast<float>(strlen(text)) * (8.0f * scale);
    }

    static void GetTempColor(bool valid, float tempC, float& r, float& g, float& b) {
        if (!valid)             { r = 0.62f; g = 0.68f; b = 0.74f; }
        else if (tempC >= 85.0f){ r = 1.00f; g = 0.30f; b = 0.25f; }
        else if (tempC >= 70.0f){ r = 1.00f; g = 0.82f; b = 0.22f; }
        else                    { r = 0.35f; g = 0.96f; b = 0.58f; }
    }

    uint32_t BuildHudVertices(HudVertex* out) {
        uint32_t vcnt = 0;
        if (g_cfg.hudMode == HudMode::Off && GetTickCount64() > g_toastExpireMs) return 0;

        float sc = (height >= 900) ? 2.0f : 1.5f;
        float adv = 8.0f * sc;
        float lineH = 10.0f * sc;
        float x = 12.0f;
        float y = 10.0f;

        float fr = 0.25f, fg = 1.0f, fb = 0.45f;
        if (g_stats.fps < 25.0f)      { fr = 1.0f; fg = 0.30f; fb = 0.25f; }
        else if (g_stats.fps < 29.0f) { fr = 1.0f; fg = 0.85f; fb = 0.20f; }

        TempSnapshot ts = g_tempMon.GetSnapshot();
        char gpuTempBuf[16], cpuTempBuf[16];
        if (ts.gpuValid) snprintf(gpuTempBuf, sizeof(gpuTempBuf), "%.0fC", ts.gpuC);
        else             snprintf(gpuTempBuf, sizeof(gpuTempBuf), "--C");
        if (ts.cpuValid) snprintf(cpuTempBuf, sizeof(cpuTempBuf), "%.0fC", ts.cpuC);
        else             snprintf(cpuTempBuf, sizeof(cpuTempBuf), "--C");

        float gr, gg, gb, cr, cg, cb;
        GetTempColor(ts.gpuValid, ts.gpuC, gr, gg, gb);
        GetTempColor(ts.cpuValid, ts.cpuC, cr, cg, cb);

        if (g_cfg.hudMode == HudMode::Compact) {
            char fpsPart[32], gpuMsPart[24];
            snprintf(fpsPart, sizeof(fpsPart), "FPS:%4.1f", g_stats.fps);
            snprintf(gpuMsPart, sizeof(gpuMsPart), " %4.1fms", g_stats.gpuMs);

            size_t totalChars = strlen(fpsPart) + 3 + 4 + strlen(gpuTempBuf) + strlen(gpuMsPart) +
                                3 + 4 + strlen(cpuTempBuf);
            float boxW = static_cast<float>(totalChars) * adv + 16.0f;
            float boxH = lineH + 8.0f;
            PushRect(out, vcnt, x - 6, y - 4, boxW, boxH, 0.03f, 0.04f, 0.06f, 0.78f);
            PushRect(out, vcnt, x - 6, y - 4, 3.0f, boxH, fr, fg, fb, 0.95f);

            float cx = x + 2.0f;
            PushTextSeg(out, vcnt, cx, y, sc, fpsPart, fr, fg, fb);
            PushTextSeg(out, vcnt, cx, y, sc, " | ", 0.45f, 0.50f, 0.58f);
            PushTextSeg(out, vcnt, cx, y, sc, "GPU:", 0.72f, 0.88f, 1.0f);
            PushTextSeg(out, vcnt, cx, y, sc, gpuTempBuf, gr, gg, gb);
            PushTextSeg(out, vcnt, cx, y, sc, gpuMsPart, 0.72f, 0.78f, 0.85f);
            PushTextSeg(out, vcnt, cx, y, sc, " | ", 0.45f, 0.50f, 0.58f);
            PushTextSeg(out, vcnt, cx, y, sc, "CPU:", 0.72f, 0.88f, 1.0f);
            PushTextSeg(out, vcnt, cx, y, sc, cpuTempBuf, cr, cg, cb);
            y += boxH;
        } else if (g_cfg.hudMode == HudMode::Full) {
            char line1[256], line2[256], line4[256], line5[256], line6[256], tempSrcBuf[64];
            const char* line7 = "F1:HUD F2:Pst F3:DRS F4:Fog F5:Shd F6:Int F8:Prof F10:AA ]:Vis PgUp/Dn:Res";

            int vdMode = GetRE8VisDiagMode();
            if (vdMode != 0) {
                snprintf(line1, sizeof(line1), "RE8 UHD630 TURBOMOD v2.0 | %s | [VIS:%s]",
                    GetPresetName(g_cfg.preset), GetRE8VisDiagName(vdMode));
            } else {
                snprintf(line1, sizeof(line1), "RE8 UHD630 TURBOMOD v2.0 | %s", GetPresetName(g_cfg.preset));
            }
            snprintf(line2, sizeof(line2), "FPS: %4.1f | 1%%Low: %4.1f | Frame: %4.1fms | GPU: %4.1fms | CPU: %4.1fms",
                g_stats.fps, g_stats.onePercentLowFps, g_stats.avgFrameMs, g_stats.gpuMs, g_stats.cpuMs);

            const char* dieTag = ts.gpuSharedDie ? " (Die)" : "";
            if (ts.source && ts.source[0]) snprintf(tempSrcBuf, sizeof(tempSrcBuf), "  [%s]", ts.source);
            else                           snprintf(tempSrcBuf, sizeof(tempSrcBuf), "  [No Sensor: HWiNFO/LHM/AB]");
            size_t tempLineChars = 10 + strlen(gpuTempBuf) + strlen(dieTag) + 7 + strlen(cpuTempBuf) + strlen(tempSrcBuf);

            uint32_t inW = (uint32_t)(width * g_stats.activeScale);
            uint32_t inH = (uint32_t)(height * g_stats.activeScale);
            snprintf(line4, sizeof(line4), "Res: %ux%u->%ux%u (%2.0f%%) | FSR:%s DRS:%s | Int:%s | Cap:%s",
                inW, inH, width, height, g_stats.activeScale * 100.0f,
                g_cfg.forceFSR ? "ON" : "OFF", g_cfg.drsEnable ? "ON" : "OFF",
                g_cfg.interlaceEnable ? "T2" : "OFF",
                g_cfg.frameCapEnable ? "30" : "OFF");

            snprintf(line5, sizeof(line5), "AA:%s | VolFog:%s | Shadow:%s | Atmo:%s | TexBias:+%d",
                GetAAName(g_cfg.disableAA ? 4 : g_cfg.aaMode),
                GetVolFogName(g_cfg.volFog), GetShadowName(g_cfg.shadows), GetAtmosphereName(g_cfg.atmosphere),
                g_cfg.texLoadLevelBias);

            snprintf(line6, sizeof(line6), "Draws:%u Disp:%u Cmd:%u | PSO:%u | VRAM:%llu/%lluMB",
                g_stats.drawCalls, g_stats.dispatches, g_stats.cmdLists, g_stats.psoCreatedTotal,
                (unsigned long long)g_stats.usedVramMB, (unsigned long long)g_stats.budgetVramMB);

            size_t maxChars = std::max({
                strlen(line1), strlen(line2), tempLineChars,
                strlen(line4), strlen(line5), strlen(line6), strlen(line7)
            });
            float boxW = std::min(static_cast<float>(maxChars) * adv + 18.0f, static_cast<float>(width) - 16.0f);
            float boxH = lineH * 7.0f + 16.0f;
            PushRect(out, vcnt, x - 6, y - 4, boxW, boxH, 0.03f, 0.04f, 0.07f, 0.80f);
            PushRect(out, vcnt, x - 6, y - 4, 4.0f, boxH, fr, fg, fb, 0.95f);

            PushText(out, vcnt, x + 2, y, sc, line1, 0.40f, 0.88f, 1.0f);
            y += lineH;

            PushText(out, vcnt, x + 2, y, sc, line2, fr, fg, fb);
            y += lineH;

            float tx = x + 2.0f;
            PushTextSeg(out, vcnt, tx, y, sc, "Temp: GPU ", 0.78f, 0.88f, 0.98f);
            PushTextSeg(out, vcnt, tx, y, sc, gpuTempBuf, gr, gg, gb);
            if (dieTag[0]) PushTextSeg(out, vcnt, tx, y, sc, dieTag, 0.60f, 0.75f, 0.85f);
            PushTextSeg(out, vcnt, tx, y, sc, " | CPU ", 0.78f, 0.88f, 0.98f);
            PushTextSeg(out, vcnt, tx, y, sc, cpuTempBuf, cr, cg, cb);
            PushTextSeg(out, vcnt, tx, y, sc, tempSrcBuf, 0.58f, 0.66f, 0.74f);
            y += lineH;

            PushText(out, vcnt, x + 2, y, sc, line4, 0.92f, 0.94f, 0.98f);
            y += lineH;

            PushText(out, vcnt, x + 2, y, sc, line5, 0.90f, 0.88f, 0.65f);
            y += lineH;

            PushText(out, vcnt, x + 2, y, sc, line6, 0.72f, 0.82f, 0.92f);
            y += lineH;

            PushText(out, vcnt, x + 2, y, sc, line7, 0.62f, 0.70f, 0.78f);
            y += lineH + 8;
        }

        if (GetTickCount64() <= g_toastExpireMs && g_toastText[0]) {
            PushRect(out, vcnt, x - 6, y, 560.0f * (sc / 1.5f), lineH + 6, 0.08f, 0.16f, 0.24f, 0.90f);
            PushText(out, vcnt, x + 2, y + 3, sc, g_toastText, 1.0f, 0.95f, 0.35f);
        }
        return vcnt;
    }

    void FlushDeepProfileIfCompleted() {
        if (g_deepState.load(std::memory_order_acquire) != (int)DeepState::PendingResolve) return;
        if (!fence || fence->GetCompletedValue() < g_deepResolveFence) return;

        LogInfo("---------- GPU PASS PROFILE [%s] ----------", g_deepReason);
        LogInfo("  Frame: FPS=%.2f | ActiveGPU=%.2fms | CPU=%.2fms | Scale=%.3f (%ux%u%s->%ux%u) | dPSO=+%u | VRAM=%llu/%lluMB",
            g_deepSnapFps, g_deepSnapGpuMs, g_deepSnapCpuMs, g_deepSnapScale,
            (uint32_t)(width * g_deepSnapScale), (uint32_t)(height * g_deepSnapScale),
            g_cfg.interlaceEnable ? "[Int]" : "", width, height,
            g_deepPsoDelta, (unsigned long long)g_stats.usedVramMB, (unsigned long long)g_stats.budgetVramMB);

        float sumListMs = 0.0f;
        int topEntry = -1;
        float topMs = 0.0f;
        uint32_t totDraws = 0, totInd = 0, totDisp = 0;

        if (deepTsMapped && g_gpuFreq > 0) {
            struct VpBucket { uint16_t w, h; uint8_t phase; float ms; uint32_t draws, indirects, dispatches; };
            VpBucket buckets[16] = {};
            int bucketCnt = 0;
            auto AddBucket = [&](uint16_t w, uint16_t h, float dms) {
                if (w == 0 || h == 0 || dms <= 0.0f || dms > 200.0f) return;
                for (int b = 0; b < bucketCnt; ++b) {
                    if (buckets[b].w == w && buckets[b].h == h) { buckets[b].ms += dms; return; }
                }
                if (bucketCnt < 16) buckets[bucketCnt++] = { w, h, 0, dms, 0, 0, 0 };
            };

            // Pass-category and per-PSO aggregators across the captured frame
            struct PassCatTotals {
                float depthOnly = 0.0f;
                float gbufOpaque = 0.0f;
                float gbuf2Side = 0.0f;
                float gbufSkin = 0.0f;
                float decal = 0.0f;
                float transUi = 0.0f;
                float fwdOpaque = 0.0f;
                float postFx = 0.0f;
                float comp384 = 0.0f;
                float compPost = 0.0f;
                float compAux = 0.0f;
                float overhead = 0.0f;
            } cats;

            struct PsoAgg {
                ID3D12PipelineState* pso = nullptr;
                uint16_t w = 0, h = 0;
                uint8_t  phase = 0;
                uint8_t  omNumRts = 0;
                uint8_t  omHasDsv = 0;
                float    ms = 0.0f;
                uint32_t draws = 0;
                uint32_t indirects = 0;
                uint32_t dispatches = 0;
                uint32_t maxGx = 0, maxGy = 0, maxGz = 0;
            };
            std::vector<PsoAgg> gfxAgg, compAgg;
            gfxAgg.reserve(128);
            compAgg.reserve(64);

            auto LookupPsoMeta = [&](ID3D12PipelineState* pso, PsoMeta& out) -> bool {
                if (!pso) return false;
                std::lock_guard<std::mutex> lk(g_psoMetaMutex);
                auto it = g_psoMeta.find(pso);
                if (it == g_psoMeta.end()) return false;
                out = it->second;
                return true;
            };

            auto AddPsoAgg = [](std::vector<PsoAgg>& vec, const DeepVpStamp& st, float dms) {
                for (auto& a : vec) {
                    if (a.pso == st.pso && a.w == st.w && a.h == st.h) {
                        a.ms += dms;
                        a.draws += st.draws;
                        a.indirects += st.indirects;
                        a.dispatches += st.dispatches;
                        if (st.gx * std::max(1u, st.gy) > a.maxGx * std::max(1u, a.maxGy)) {
                            a.maxGx = st.gx; a.maxGy = st.gy; a.maxGz = st.gz;
                        }
                        return;
                    }
                }
                PsoAgg a;
                a.pso = st.pso; a.w = st.w; a.h = st.h; a.phase = st.phase;
                a.omNumRts = st.omNumRts; a.omHasDsv = st.omHasDsv;
                a.ms = dms; a.draws = st.draws; a.indirects = st.indirects; a.dispatches = st.dispatches;
                a.maxGx = st.gx; a.maxGy = st.gy; a.maxGz = st.gz;
                vec.push_back(a);
            };

            std::vector<int> evIdx;
            evIdx.reserve(512);

            for (int e = 0; e < g_deepEntryCount && e < kMaxDeepEntries; ++e) {
                auto& ent = g_deepEntries[e];
                uint64_t t0 = deepTsMapped[ent.tsStart];
                uint64_t t1 = deepTsMapped[ent.tsEnd];
                float ms = (t1 > t0) ? static_cast<float>((double)(t1 - t0) * 1000.0 / (double)g_gpuFreq) : 0.0f;
                if (ms > 500.0f) ms = 0.0f;
                sumListMs += ms;
                if (ms > topMs) { topMs = ms; topEntry = e; }

                totDraws += ent.draws; totInd += ent.indirects; totDisp += ent.dispatches;

                // Aggregate intra-list viewport+phase (Graphics vs Compute) durations & draw/ind/disp counts
                VpBucket localB[kMaxVpsPerList] = {};
                int localBCnt = 0;
                float preVpMs = 0.0f;
                uint32_t preD = 0, preI = 0, preC = 0;
                auto AddLocal = [&](uint16_t w, uint16_t h, uint8_t phase, float dms, uint32_t d, uint32_t ind, uint32_t disp) {
                    if (w == 0 || h == 0) {
                        if (dms >= 0.0f && dms <= 200.0f) { preVpMs += dms; preD += d; preI += ind; preC += disp; }
                        return;
                    }
                    if (dms < 0.0f || dms > 200.0f) return;
                    if (dms < 0.01f && d == 0 && ind == 0 && disp == 0) return;
                    for (int b = 0; b < localBCnt; ++b) {
                        if (localB[b].w == w && localB[b].h == h && localB[b].phase == phase) {
                            localB[b].ms += dms;
                            localB[b].draws += d;
                            localB[b].indirects += ind;
                            localB[b].dispatches += disp;
                            return;
                        }
                    }
                    if (localBCnt < kMaxVpsPerList) localB[localBCnt++] = { w, h, phase, dms, d, ind, disp };
                };

                if (ent.cmd && t1 > t0 && g_deepVpStampCount > 0) {
                    evIdx.clear();
                    for (int s = 0; s < g_deepVpStampCount; ++s) {
                        if (g_deepVpStamps[s].cmd == ent.cmd) {
                            uint64_t ts = deepTsMapped[g_deepVpStamps[s].tsIdx];
                            if (ts >= t0 && ts <= t1) evIdx.push_back(s);
                        }
                    }
                    if (!evIdx.empty()) {
                        uint64_t firstTs = deepTsMapped[g_deepVpStamps[evIdx[0]].tsIdx];
                        if (firstTs > t0) {
                            float leadMs = static_cast<float>((double)(firstTs - t0) * 1000.0 / (double)g_gpuFreq);
                            if (leadMs > 0.0f && leadMs < 200.0f) {
                                preVpMs += leadMs;
                                cats.overhead += leadMs;
                            }
                        }
                    }
                    for (size_t k = 0; k < evIdx.size(); ++k) {
                        const DeepVpStamp& st = g_deepVpStamps[evIdx[k]];
                        uint64_t a = deepTsMapped[st.tsIdx];
                        uint64_t b = (k + 1 < evIdx.size()) ? deepTsMapped[g_deepVpStamps[evIdx[k + 1]].tsIdx] : t1;
                        if (b >= a) {
                            float dms = (b > a) ? static_cast<float>((double)(b - a) * 1000.0 / (double)g_gpuFreq) : 0.0f;
                            if (dms > 200.0f) dms = 0.0f;
                            AddBucket(st.w, st.h, dms);
                            AddLocal(st.w, st.h, st.phase, dms, st.draws, st.indirects, st.dispatches);

                            if (st.phase == 1) {
                                if (st.w >= 280 && st.w <= 520) cats.comp384 += dms;
                                else if (st.w > 520)            cats.compPost += dms;
                                else                            cats.compAux += dms;
                                AddPsoAgg(compAgg, st, dms);
                            } else {
                                PsoMeta pm;
                                bool hasPm = LookupPsoMeta(st.pso, pm);
                                uint8_t nrt = hasPm ? pm.numRTs : st.omNumRts;
                                bool hasDsv = hasPm ? (pm.dsvFmt != 0) : (st.omHasDsv != 0);
                                bool isBlend = hasPm && (pm.blendEn != 0);
                                if (nrt == 0) {
                                    cats.depthOnly += dms;
                                } else if (isBlend) {
                                    if (nrt >= 2) cats.decal += dms;
                                    else          cats.transUi += dms;
                                } else if (nrt >= 3) {
                                    if (hasPm && (pm.flags & 1u))          cats.gbufSkin += dms;
                                    else if (hasPm && pm.cullMode == 1u)   cats.gbuf2Side += dms;
                                    else                                   cats.gbufOpaque += dms;
                                } else {
                                    if (hasDsv) cats.fwdOpaque += dms;
                                    else        cats.postFx += dms;
                                }
                                AddPsoAgg(gfxAgg, st, dms);
                            }
                        }
                    }
                }

                char vpBuf[512] = "none";
                if (localBCnt > 0 || preVpMs >= 0.05f) {
                    int pos = 0;
                    if (preVpMs >= 0.05f) {
                        uint32_t pd = preD ? preD : ent.preDraws;
                        uint32_t pi = preI ? preI : ent.preIndirects;
                        uint32_t pc = preC ? preC : ent.preDispatches;
                        pos += snprintf(vpBuf + pos, sizeof(vpBuf) - pos, "pre:%.2fms(%u/%u/%u)",
                            preVpMs, pd, pi, pc);
                    }
                    for (int v = 0; v < localBCnt && pos < 460; ++v) {
                        bool hasSplit = false;
                        for (int u = 0; u < localBCnt; ++u) {
                            if (u != v && localB[u].w == localB[v].w && localB[u].h == localB[v].h) {
                                hasSplit = true;
                                break;
                            }
                        }
                        const char* tag = hasSplit ? (localB[v].phase ? "C" : "G") : "";
                        pos += snprintf(vpBuf + pos, sizeof(vpBuf) - pos, "%s%ux%u%s:%.2fms(%u/%u/%u)",
                            pos ? "," : "", localB[v].w, localB[v].h, tag, localB[v].ms,
                            localB[v].draws, localB[v].indirects, localB[v].dispatches);
                    }
                } else if (ent.vpCount > 0) {
                    int pos = 0;
                    for (int v = 0; v < ent.vpCount && pos < 460; ++v) {
                        pos += snprintf(vpBuf + pos, sizeof(vpBuf) - pos, "%s%ux%u",
                            v ? "," : "", ent.vpW[v], ent.vpH[v]);
                    }
                }
                LogInfo("  Batch[%u].List[%u]: %6.2f ms | draws=%4u ind=%4u disp=%4u | vp=[%s]",
                    (unsigned)ent.batchIdx, (unsigned)ent.listIdx, ms,
                    ent.draws, ent.indirects, ent.dispatches, vpBuf);
            }

            if (bucketCnt > 0) {
                std::sort(buckets, buckets + bucketCnt, [](const VpBucket& a, const VpBucket& b) { return a.ms > b.ms; });
                char lineBuf[384] = {};
                int pos = snprintf(lineBuf, sizeof(lineBuf), "  VpBreakdown:");
                for (int b = 0; b < bucketCnt && pos < 340; ++b) {
                    pos += snprintf(lineBuf + pos, sizeof(lineBuf) - pos, " %s%ux%u=%.2fms",
                        b ? "| " : "", buckets[b].w, buckets[b].h, buckets[b].ms);
                }
                LogInfo("%s", lineBuf);
            }

            // 1) Pass-Category GPU time summary (pinpoints Depth vs GBuf vs 2-Sided vs Skin vs Decal vs PostFX vs Compute!)
            LogInfo("  PassCats(ts=%d/%d): Depth=%.2f | GBuf=%.2f GBuf2S=%.2f GBufSkin=%.2f | Decal=%.2f Trans=%.2f Fwd=%.2f Post=%.2f | Comp384=%.2f CompPost=%.2f CompAux=%.2f",
                g_deepVpStampCount, kMaxIntraTs,
                cats.depthOnly, cats.gbufOpaque, cats.gbuf2Side, cats.gbufSkin,
                cats.decal, cats.transUi, cats.fwdOpaque, cats.postFx,
                cats.comp384, cats.compPost, cats.compAux);

            // 2) Top 8 heaviest Graphics PSOs
            if (!gfxAgg.empty()) {
                std::sort(gfxAgg.begin(), gfxAgg.end(), [](const PsoAgg& a, const PsoAgg& b) { return a.ms > b.ms; });
                int showN = static_cast<int>(std::min<size_t>(gfxAgg.size(), 8));
                for (int row = 0; row < showN; row += 4) {
                    char buf[768] = {};
                    int pos = snprintf(buf, sizeof(buf), "  TopGfx[%d-%d]:", row + 1, std::min(showN, row + 4));
                    for (int i = row; i < showN && i < row + 4 && pos < 700; ++i) {
                        const auto& a = gfxAgg[i];
                        PsoMeta pm;
                        bool hasPm = LookupPsoMeta(a.pso, pm);
                        char cullC = (pm.cullMode == 1u) ? 'N' : (pm.cullMode == 2u) ? 'F' : (pm.cullMode == 3u) ? 'B' : '?';
                        const char* bTag = (hasPm && pm.blendEn) ? "B" : "";
                        const char* sTag = (hasPm && (pm.flags & 1u)) ? ",SK" : "";
                        const char* iTag = (hasPm && (pm.flags & 2u)) ? ",IN" : "";
                        char vpStr[20];
                        if (a.w > 0 && a.h > 0) snprintf(vpStr, sizeof(vpStr), "%ux%u", a.w, a.h);
                        else                    snprintf(vpStr, sizeof(vpStr), "pre");
                        char opStr[24] = {};
                        if (hasPm && (pm.instCount > 0 || pm.texOps > 0)) {
                            snprintf(opStr, sizeof(opStr), " op=%u/%u", (unsigned)pm.instCount, (unsigned)pm.texOps);
                        }
                        pos += snprintf(buf + pos, sizeof(buf) - pos,
                            " #%d:%.2fms(%s d=%u+%u RT%u%s C=%c%s%s %uK%s [%s] %08X)",
                            i + 1, a.ms, vpStr, a.draws, a.indirects,
                            hasPm ? (unsigned)pm.numRTs : (unsigned)a.omNumRts, bTag, cullC, sTag, iTag,
                            hasPm ? (unsigned)((pm.psBytes ? pm.psBytes : pm.vsBytes) / 1024u) : 0u,
                            opStr,
                            (hasPm && pm.tag[0]) ? pm.tag : "?",
                            hasPm ? pm.shaderHash : 0u);
                    }
                    LogInfo("%s", buf);
                }
            }

            // 3) Top 8 heaviest Compute PSOs
            if (!compAgg.empty()) {
                std::sort(compAgg.begin(), compAgg.end(), [](const PsoAgg& a, const PsoAgg& b) { return a.ms > b.ms; });
                int showN = static_cast<int>(std::min<size_t>(compAgg.size(), 8));
                for (int row = 0; row < showN; row += 4) {
                    char buf[768] = {};
                    int pos = snprintf(buf, sizeof(buf), "  TopComp[%d-%d]:", row + 1, std::min(showN, row + 4));
                    for (int i = row; i < showN && i < row + 4 && pos < 700; ++i) {
                        const auto& a = compAgg[i];
                        PsoMeta pm;
                        bool hasPm = LookupPsoMeta(a.pso, pm);
                        char vpStr[20];
                        if (a.w > 0 && a.h > 0) snprintf(vpStr, sizeof(vpStr), "%ux%u", a.w, a.h);
                        else                    snprintf(vpStr, sizeof(vpStr), "pre");
                        char opStr[24] = {};
                        if (hasPm && (pm.instCount > 0 || pm.texOps > 0)) {
                            snprintf(opStr, sizeof(opStr), " op=%u/%u", (unsigned)pm.instCount, (unsigned)pm.texOps);
                        }
                        pos += snprintf(buf + pos, sizeof(buf) - pos,
                            " #%d:%.2fms(%s x%u g=%ux%ux%u %uK%s [%s] %08X)",
                            i + 1, a.ms, vpStr, a.dispatches, a.maxGx, a.maxGy, a.maxGz,
                            hasPm ? (unsigned)(pm.psBytes / 1024u) : 0u,
                            opStr,
                            (hasPm && pm.tag[0]) ? pm.tag : "?",
                            hasPm ? pm.shaderHash : 0u);
                    }
                    LogInfo("%s", buf);
                }
            }
        }
        const char* diag = "OK (Within 30 FPS budget)";
        if (g_deepPsoDelta >= 5) diag = "SHADER COMPILE STUTTER (new DX12 PSOs compiled)";
        else if (g_deepSnapCpuMs > 30.0f && g_deepSnapGpuMs < 24.0f) diag = "CPU BOUND";
        else if (topEntry >= 0 && g_deepEntries[topEntry].dispatches > g_deepEntries[topEntry].draws) diag = "GPU COMPUTE / LIGHTING / POSTFX BOUND";
        else if (g_deepSnapGpuMs > 32.0f) diag = "GPU RASTER / FILLRATE / DRAW BOUND";
        if (topEntry >= 0) {
            LogInfo("  SumLists=%.2fms (Top=B[%u].L[%u] %.2fms) | TotalDraws=%u Ind=%u Disp=%u | Diagnosis: %s",
                sumListMs, (unsigned)g_deepEntries[topEntry].batchIdx, (unsigned)g_deepEntries[topEntry].listIdx,
                topMs, totDraws, totInd, totDisp, diag);
        } else {
            LogInfo("  SumLists=%.2fms | TotalDraws=%u Ind=%u Disp=%u | Diagnosis: %s",
                sumListMs, totDraws, totInd, totDisp, diag);
        }

        // Refresh latest GPU/CPU temperature right before dumping diagnostic snapshot
        {
            TempSnapshot tsNow = g_tempMon.GetSnapshot();
            g_stats.gpuTempC     = tsNow.gpuC;
            g_stats.cpuTempC     = tsNow.cpuC;
            g_stats.gpuTempValid = tsNow.gpuValid;
            g_stats.cpuTempValid = tsNow.cpuValid;
        }

        DumpRE8EngineDiagnostics();
        g_deepState.store((int)DeepState::Idle, std::memory_order_release);
    }

    void EvaluateCompletedFlashSlot(uint32_t slot) {
        if (!flashReady || !flashMapped) return;
        FlashSlotMeta& m = flashMeta[slot];
        if (!m.valid) return;
        m.valid = false;

        const uint8_t* base = flashMapped + (SIZE_T)slot * kFlashSlotBytes;
        int sumLuma = 0;
        int maxLuma = 0;
        int whiteProbes = 0;
        int pureWhiteProbes = 0;
        for (int p = 0; p < kFlashProbes; ++p) {
            const uint8_t* pb = base + (SIZE_T)p * kFlashProbeStride;
            int rSum = 0, gSum = 0, bSum = 0;
            // 2x2 pixels: row 0 at offset 0 (px 0..1), row 1 at offset 256 (px 0..1)
            const uint8_t* px[4] = { pb + 0, pb + 4, pb + 256, pb + 260 };
            for (int k = 0; k < 4; ++k) {
                rSum += px[k][0];
                gSum += px[k][1];
                bSum += px[k][2];
            }
            int c0 = rSum >> 2, c1 = gSum >> 2, c2 = bSum >> 2;
            int cMin = std::min({ c0, c1, c2 });
            int luma = (c0 + c1 + c2) / 3;
            sumLuma += luma;
            if (luma > maxLuma) maxLuma = luma;
            if (cMin >= 220) ++whiteProbes;
            if (cMin >= 245) ++pureWhiteProbes;
        }
        int avgLuma = sumLuma / kFlashProbes;

        auto& d = g_flashDet;
        if (m.in3DScene && d.hasPrev && d.prevIn3D) {
            if (!d.active) {
                bool fullJump = (avgLuma >= d.prevAvgLuma + 35 && avgLuma >= 120) ||
                                (whiteProbes >= d.prevWhite + 3);
                bool spotJump = (maxLuma >= d.prevMaxLuma + 85 && pureWhiteProbes >= d.prevPureWhite + 1);
                if (fullJump || spotJump) {
                    d.active        = true;
                    d.startFrame    = m.frameIdx;
                    d.startTickMs   = m.tickMs;
                    d.durFrames     = 1;
                    d.baseAvgLuma   = d.prevAvgLuma;
                    d.baseMaxLuma   = d.prevMaxLuma;
                    d.baseWhite     = d.prevWhite;
                    d.basePureWhite = d.prevPureWhite;
                    d.peakAvgLuma   = avgLuma;
                    d.peakMaxLuma   = maxLuma;
                    d.peakWhite     = whiteProbes;
                    d.peakPureWhite = pureWhiteProbes;
                    d.baseDraws     = d.prevDraws;
                    d.baseDisp      = d.prevDisp;
                    d.flashDraws    = m.draws;
                    d.flashDisp     = m.dispatches;
                    d.sumPso        = m.dPso;
                    d.sumShadowSkip = m.dShadowSkip;
                    d.sumFsrResize  = m.dFsrResize;
                    d.flashScale    = m.scale;
                    d.flashGpuMs    = m.gpuMs;
                }
            } else {
                ++d.durFrames;
                if (avgLuma > d.peakAvgLuma) d.peakAvgLuma = avgLuma;
                if (maxLuma > d.peakMaxLuma) d.peakMaxLuma = maxLuma;
                if (whiteProbes > d.peakWhite) d.peakWhite = whiteProbes;
                if (pureWhiteProbes > d.peakPureWhite) d.peakPureWhite = pureWhiteProbes;
                d.sumPso        += m.dPso;
                d.sumShadowSkip += m.dShadowSkip;
                d.sumFsrResize  += m.dFsrResize;

                bool returned = (avgLuma <= d.peakAvgLuma - 25 && whiteProbes <= d.baseWhite + 1 && pureWhiteProbes <= d.basePureWhite) ||
                                (d.peakWhite <= d.baseWhite + 2 && maxLuma <= d.peakMaxLuma - 60 && pureWhiteProbes <= d.basePureWhite);
                if (returned && d.durFrames <= 10) {
                    ++g_session.whiteFlashesDetected;
                    if (d.sumShadowSkip > 0) ++g_session.flashesWithShadowSkip;
                    if (d.sumPso > 0)        ++g_session.flashesWithPso;
                    if (d.sumFsrResize > 0)  ++g_session.flashesWithFsrResize;
                    if (d.peakAvgLuma > g_session.peakFlashLuma) g_session.peakFlashLuma = d.peakAvgLuma;

                    if (d.loggedCount < 10 && (m.tickMs - d.lastLogTickMs >= 2000)) {
                        ++d.loggedCount;
                        d.lastLogTickMs = m.tickMs;
                        const char* pat = (d.peakWhite >= 10) ? "FULLSCREEN" : (d.peakWhite >= 3) ? "PARTIAL" : "LOCAL_SPOT";
                        int flDur = std::max(1, d.durFrames - 1);
                        LogInfo("[WHITE_FLASH_#%u] Frame %llu (dur=%df ~%dms) | Pattern=%s | AvgLuma: %d->%d->%d | MaxLuma: %d->%d->%d | WhiteCells: %d->%d->%d/16 (Pure:%d)",
                            d.loggedCount, (unsigned long long)d.startFrame, flDur, flDur * 33, pat,
                            d.baseAvgLuma, d.peakAvgLuma, avgLuma,
                            d.baseMaxLuma, d.peakMaxLuma, maxLuma,
                            d.baseWhite, d.peakWhite, whiteProbes, d.peakPureWhite);
                        LogInfo("  FlashContext: dShadowSkip=+%llu | dPSO=+%u | dFsrResize=+%u | Scale=%.2f GPU=%.1fms | Draws=%u(base=%u) Disp=%u(base=%u) | AA=%s Shd=%s VolFog=%s",
                            (unsigned long long)d.sumShadowSkip, d.sumPso, d.sumFsrResize,
                            d.flashScale, d.flashGpuMs,
                            d.flashDraws, d.baseDraws, d.flashDisp, d.baseDisp,
                            GetAAName(g_cfg.disableAA ? 4 : g_cfg.aaMode),
                            GetShadowName(g_cfg.shadows), GetVolFogName(g_cfg.volFog));
                    }
                    d.active = false;
                } else if (d.durFrames > 10) {
                    // Sustained bright scene (not a brief flash) -> cancel cleanly
                    d.active = false;
                }
            }
        } else {
            d.active = false;
        }

        d.hasPrev       = true;
        d.prevIn3D      = m.in3DScene;
        d.prevAvgLuma   = avgLuma;
        d.prevMaxLuma   = maxLuma;
        d.prevWhite     = whiteProbes;
        d.prevPureWhite = pureWhiteProbes;
        d.prevDraws     = m.draws;
        d.prevDisp      = m.dispatches;
    }

    void RenderAndMeasureEnd(IDXGISwapChain* sc, uint64_t frameIdx) {
        if (!Init(sc) || failed) return;
        if (!EnsureBackBuffers(sc)) return;

        FlushDeepProfileIfCompleted();

        uint32_t slot = static_cast<uint32_t>(frameIdx % kNumFramesInFlight);
        if (slotFenceVal[slot] != 0 && fence->GetCompletedValue() < slotFenceVal[slot]) {
            fence->SetEventOnCompletion(slotFenceVal[slot], fenceEvent);
            WaitForSingleObject(fenceEvent, 100);
        }

        // Read back the completed 4x4 flash probes from 4 frames ago (zero GPU stall!)
        EvaluateCompletedFlashSlot(slot);

        uint32_t bbIdx = g_swapChain3 ? g_swapChain3->GetCurrentBackBufferIndex() : 0;
        if (bbIdx >= bufferCount || !backBuffers[bbIdx]) return;

        allocs[slot]->Reset();
        cmdList->Reset(allocs[slot], nullptr);

        if (!fontUploaded && fontTex && fontUpload) {
            D3D12_TEXTURE_COPY_LOCATION dst = {};
            dst.pResource = fontTex;
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION src = {};
            src.pResource = fontUpload;
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.PlacedFootprint.Footprint = { DXGI_FORMAT_R8_UNORM, 128, 48, 1, 256 };
            cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

            D3D12_RESOURCE_BARRIER b = {};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = fontTex;
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmdList->ResourceBarrier(1, &b);
            fontUploaded = true;
        }

        if (tsHeap && tsReadback && slotHasTs[slot]) {
            cmdList->EndQuery(tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, slot * 2 + 1);
            cmdList->ResolveQueryData(tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, slot * 2, 2,
                tsReadback, slot * 2 * sizeof(uint64_t));
        }

        // If this was a Deep Profile capture frame, resolve all per-list & intra-list viewport timestamps now!
        bool finishingDeep = (g_deepState.load(std::memory_order_acquire) == (int)DeepState::Capturing);
        if (finishingDeep && deepReady) {
            int intraCountSnap = 0;
            {
                std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
                g_deepAcceptIntra.store(false, std::memory_order_release);
                intraCountSnap = g_deepVpStampCount;
            }
            if (g_deepTsUsed > 0) {
                cmdList->ResolveQueryData(deepTsHeap, D3D12_QUERY_TYPE_TIMESTAMP, 0,
                    g_deepTsUsed, deepTsReadback, 0);
            }
            if (intraCountSnap > 0) {
                cmdList->ResolveQueryData(deepTsHeap, D3D12_QUERY_TYPE_TIMESTAMP, kMaxDeepTs,
                    intraCountSnap, deepTsReadback, (UINT64)kMaxDeepTs * sizeof(uint64_t));
            }
        }

        D3D12_RESOURCE_STATES bbState = D3D12_RESOURCE_STATE_PRESENT;

        // 1) Copy 16 tiny 2x2px probes from pure game backbuffer BEFORE drawing HUD (<0.02ms!)
        if (flashReady && flashReadback && Is4ByteUnormFormat(rtvFormat) && width >= 16 && height >= 16) {
            D3D12_RESOURCE_BARRIER b = {};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = backBuffers[bbIdx];
            b.Transition.StateBefore = bbState;
            b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmdList->ResourceBarrier(1, &b);
            bbState = D3D12_RESOURCE_STATE_COPY_SOURCE;

            D3D12_TEXTURE_COPY_LOCATION srcLoc = {};
            srcLoc.pResource = backBuffers[bbIdx];
            srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            srcLoc.SubresourceIndex = 0;

            for (int gy = 0; gy < kFlashGridY; ++gy) {
                UINT py = std::min<UINT>((height * (2 * gy + 1)) / (2 * kFlashGridY), height - 2);
                for (int gx = 0; gx < kFlashGridX; ++gx) {
                    UINT px = std::min<UINT>((width * (2 * gx + 1)) / (2 * kFlashGridX), width - 2);
                    int p = gy * kFlashGridX + gx;
                    D3D12_TEXTURE_COPY_LOCATION dstLoc = {};
                    dstLoc.pResource = flashReadback;
                    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    dstLoc.PlacedFootprint.Offset = (UINT64)slot * kFlashSlotBytes + (UINT64)p * kFlashProbeStride;
                    dstLoc.PlacedFootprint.Footprint.Format = rtvFormat;
                    dstLoc.PlacedFootprint.Footprint.Width = 2;
                    dstLoc.PlacedFootprint.Footprint.Height = 2;
                    dstLoc.PlacedFootprint.Footprint.Depth = 1;
                    dstLoc.PlacedFootprint.Footprint.RowPitch = 256;
                    D3D12_BOX box = { px, py, 0, px + 2, py + 2, 1 };
                    cmdList->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, &box);
                }
            }

            uint64_t curShSkip = GetRE8ShadowCastSkipCount();
            uint32_t curPso    = g_totalPSOs.load(std::memory_order_relaxed);
            uint32_t curFsrRz  = GetRE8FsrResizeCount();
            FlashSlotMeta& m   = flashMeta[slot];
            m.valid       = true;
            m.in3DScene   = (g_stats.drawCalls >= 100);
            m.frameIdx    = frameIdx;
            m.tickMs      = GetTickCount64();
            m.draws       = g_stats.drawCalls;
            m.dispatches  = g_stats.dispatches;
            m.dShadowSkip = (curShSkip >= g_flashDet.lastShadowSkipSnap) ? (curShSkip - g_flashDet.lastShadowSkipSnap) : 0;
            m.dPso        = (curPso >= g_flashDet.lastPsoSnap) ? (curPso - g_flashDet.lastPsoSnap) : 0;
            m.dFsrResize  = (curFsrRz >= g_flashDet.lastFsrResizeSnap) ? (curFsrRz - g_flashDet.lastFsrResizeSnap) : 0;
            m.scale       = g_stats.activeScale;
            m.gpuMs       = g_stats.gpuMs;
            g_flashDet.lastShadowSkipSnap = curShSkip;
            g_flashDet.lastPsoSnap        = curPso;
            g_flashDet.lastFsrResizeSnap  = curFsrRz;
        }

        // 2) Draw lightweight HUD overlay
        if (pso && rootSig && vbMapped && fontUploaded) {
            HudVertex* slice = vbMapped + slot * kMaxHudVerts;
            uint32_t vcnt = BuildHudVertices(slice);
            if (vcnt > 0) {
                D3D12_RESOURCE_BARRIER b = {};
                b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                b.Transition.pResource = backBuffers[bbIdx];
                b.Transition.StateBefore = bbState;
                b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
                b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                cmdList->ResourceBarrier(1, &b);
                bbState = D3D12_RESOURCE_STATE_RENDER_TARGET;

                D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
                rtv.ptr += (SIZE_T)bbIdx * rtvDescSize;
                g_insideModSubmit.store(true, std::memory_order_relaxed);
                cmdList->OMSetRenderTargets(1, &rtv, FALSE, nullptr);

                D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
                D3D12_RECT scRect = { 0, 0, (LONG)width, (LONG)height };
                cmdList->RSSetViewports(1, &vp);
                cmdList->RSSetScissorRects(1, &scRect);

                ID3D12DescriptorHeap* heaps[1] = { srvHeap };
                cmdList->SetDescriptorHeaps(1, heaps);
                cmdList->SetGraphicsRootSignature(rootSig);
                cmdList->SetPipelineState(pso);
                cmdList->SetGraphicsRootDescriptorTable(0, srvHeap->GetGPUDescriptorHandleForHeapStart());
                cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

                D3D12_VERTEX_BUFFER_VIEW vbv = {};
                vbv.BufferLocation = vbUpload->GetGPUVirtualAddress() + (UINT64)slot * kMaxHudVerts * sizeof(HudVertex);
                vbv.SizeInBytes = vcnt * sizeof(HudVertex);
                vbv.StrideInBytes = sizeof(HudVertex);
                cmdList->IASetVertexBuffers(0, 1, &vbv);

                cmdList->DrawInstanced(vcnt, 1, 0, 0);
                g_insideModSubmit.store(false, std::memory_order_relaxed);
            }
        }

        if (bbState != D3D12_RESOURCE_STATE_PRESENT) {
            D3D12_RESOURCE_BARRIER b = {};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = backBuffers[bbIdx];
            b.Transition.StateBefore = bbState;
            b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            cmdList->ResourceBarrier(1, &b);
        }

        cmdList->Close();
        ID3D12CommandList* lists[1] = { cmdList };
        g_insideModSubmit.store(true, std::memory_order_relaxed);
        if (g_origExecuteCommandLists)
            g_origExecuteCommandLists(g_presentQueue, 1, lists);
        else
            g_presentQueue->ExecuteCommandLists(1, lists);
        g_insideModSubmit.store(false, std::memory_order_relaxed);

        uint64_t fv = ++fenceCounter;
        g_presentQueue->Signal(fence, fv);
        slotFenceVal[slot] = fv;

        if (finishingDeep) {
            g_deepResolveFence = fv;
            g_deepSnapFps   = g_stats.fps;
            g_deepSnapGpuMs = g_stats.gpuMs;
            g_deepSnapCpuMs = g_stats.cpuMs;
            g_deepSnapScale = g_stats.activeScale;
            uint32_t curPso = g_totalPSOs.load(std::memory_order_relaxed);
            g_deepPsoDelta  = (curPso >= g_deepPsoBefore) ? (curPso - g_deepPsoBefore) : 0;
            SetRE8CullDiagCapture(false);
            g_deepState.store((int)DeepState::PendingResolve, std::memory_order_release);
        }
    }

    void MarkFrameGpuStartOnFirstSubmit(uint64_t curFrameIdx) {
        if (!initialized || failed || !tsHeap || !tsStartCmdList) return;
        uint32_t slot = static_cast<uint32_t>(curFrameIdx % kNumFramesInFlight);
        if (slotFenceVal[slot] != 0 && fence->GetCompletedValue() < slotFenceVal[slot]) {
            slotHasTs[slot] = false;
            return;
        }
        if (slotHasTs[slot] && tsMapped && g_gpuFreq > 0) {
            uint64_t t0 = tsMapped[slot * 2 + 0];
            uint64_t t1 = tsMapped[slot * 2 + 1];
            if (t1 > t0) {
                float ms = static_cast<float>((double)(t1 - t0) * 1000.0 / (double)g_gpuFreq);
                if (ms > 0.1f && ms < 500.0f) {
                    g_smoothedGpuMs = g_smoothedGpuMs * 0.82f + ms * 0.18f;
                    g_stats.gpuMs = g_smoothedGpuMs;
                }
            }
        }
        tsStartAllocs[slot]->Reset();
        tsStartCmdList->Reset(tsStartAllocs[slot], nullptr);
        tsStartCmdList->EndQuery(tsHeap, D3D12_QUERY_TYPE_TIMESTAMP, slot * 2 + 0);
        tsStartCmdList->Close();
        ID3D12CommandList* lists[1] = { tsStartCmdList };
        g_insideModSubmit.store(true, std::memory_order_relaxed);
        if (g_origExecuteCommandLists)
            g_origExecuteCommandLists(g_presentQueue, 1, lists);
        else
            g_presentQueue->ExecuteCommandLists(1, lists);
        g_insideModSubmit.store(false, std::memory_order_relaxed);
        slotHasTs[slot] = true;
    }
} g_hud;

// =========================================================================
// Hotkeys
// =========================================================================
static bool g_keyPrev[256] = {};
static bool KeyJustPressed(int vk) {
    bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    bool fired = down && !g_keyPrev[vk];
    g_keyPrev[vk] = down;
    return fired;
}

static void PollHotkeys() {
    if (KeyJustPressed(VK_F1)) {
        int next = ((int)g_cfg.hudMode + 1) % 3;
        g_cfg.hudMode = (HudMode)next;
        g_tempMon.SetHudVisible(g_cfg.hudMode != HudMode::Off);
        const char* names[3] = { "FULL", "COMPACT", "OFF" };
        ShowToast("HUD Mode: %s", names[next]);
    }
    if (KeyJustPressed(VK_F2)) {
        int next = (g_cfg.preset + 1) % 4;
        SetRE8VisDiagMode(0);
        ApplyPreset(g_cfg, next);
        g_drsScale = g_cfg.renderScale;
        ShowToast("Preset -> %s", GetPresetName(next));
        LogInfo("User switched Preset -> %s", GetPresetName(next));
    }
    if (KeyJustPressed(VK_F3)) {
        g_cfg.drsEnable = !g_cfg.drsEnable;
        g_configDirty.store(true);
        ShowToast("DRS: %s [%.0f%%..%.0f%%]",
            g_cfg.drsEnable ? "ON" : "OFF", g_cfg.drsMinScale * 100.0f, g_cfg.drsMaxScale * 100.0f);
    }
    if (KeyJustPressed(VK_F4)) {
        int next = ((int)g_cfg.volFog + 1) % 3;
        g_cfg.volFog = (VolFogMode)next;
        g_configDirty.store(true);
        ShowToast("Volumetric Fog -> %s", GetVolFogName(g_cfg.volFog));
    }
    if (KeyJustPressed(VK_F5)) {
        int next = ((int)g_cfg.shadows + 1) % 4;
        g_cfg.shadows = (ShadowMode)next;
        g_configDirty.store(true);
        ShowToast("Shadows -> %s", GetShadowName(g_cfg.shadows));
    }
    if (KeyJustPressed(VK_F6)) {
        g_cfg.interlaceEnable = !g_cfg.interlaceEnable;
        g_configDirty.store(true);
        ShowToast("Interlaced -> %s", g_cfg.interlaceEnable ? "ON (Temporal)" : "OFF");
    }
    if (KeyJustPressed(VK_F7)) {
        LoadConfigIni();
        g_drsScale = g_cfg.renderScale;
        ShowToast("Reloaded uhd630_mod.ini (%s)", GetPresetName(g_cfg.preset));
    }
    if (KeyJustPressed(VK_F8)) {
        RequestDeepProfile("MANUAL_F8");
        ShowToast("Capturing deep GPU pass profile -> uhd630_mod.log");
    }
    if (KeyJustPressed(VK_F9)) {
        g_cfg.frameCapEnable = !g_cfg.frameCapEnable;
        ShowToast("Frame Cap -> %s", g_cfg.frameCapEnable ? "30 FPS LOCKED" : "UNCAPPED");
    }
    if (KeyJustPressed(VK_F10)) {
        int cur = g_cfg.disableAA ? 4 : g_cfg.aaMode;
        int next = (cur == 1) ? 2 : (cur == 2) ? 0 : (cur == 0) ? 4 : 1;
        g_cfg.aaMode = next;
        g_cfg.disableAA = (next == 4);
        g_configDirty.store(true);
        ShowToast("Anti-Aliasing -> %s", GetAAName(next));
    }
    if (KeyJustPressed(VK_OEM_6)) { // ']' key (works on compact 60%/65% keyboards!)
        int next = (GetRE8VisDiagMode() + 1) % 6;
        SetRE8VisDiagMode(next);
        g_configDirty.store(true);
        ShowToast("VisDiag [%d/5] -> %s (press F8 to log)", next, GetRE8VisDiagName(next));
    }
    if (KeyJustPressed(VK_PRIOR)) {
        g_cfg.drsEnable = false;
        g_drsScale = std::clamp(g_drsScale + 0.05f, 0.25f, 1.0f);
        g_cfg.renderScale = g_drsScale;
        g_configDirty.store(true);
        ShowToast("Manual Scale -> %.0f%% (DRS paused)", g_drsScale * 100.0f);
    }
    if (KeyJustPressed(VK_NEXT)) {
        g_cfg.drsEnable = false;
        g_drsScale = std::clamp(g_drsScale - 0.05f, 0.25f, 1.0f);
        g_cfg.renderScale = g_drsScale;
        g_configDirty.store(true);
        ShowToast("Manual Scale -> %.0f%% (DRS paused)", g_drsScale * 100.0f);
    }
}

// =========================================================================
// Telemetry, Session Summary, Smart DRS, and Hybrid 30 FPS Frame Pacer
// =========================================================================
static void UpdateTelemetryAndDRS(float rawFrameMs, float workCpuMs) {
    g_frameTimesMs[g_frameTimeIdx] = rawFrameMs;
    g_frameTimeIdx = (g_frameTimeIdx + 1) % 120;
    if (g_frameTimeCount < 120) ++g_frameTimeCount;

    g_smoothedFrameMs = g_smoothedFrameMs * 0.90f + rawFrameMs * 0.10f;
    g_stats.avgFrameMs = g_smoothedFrameMs;
    g_stats.fps = (g_smoothedFrameMs > 0.1f) ? (1000.0f / g_smoothedFrameMs) : 0.0f;
    g_stats.cpuMs = g_stats.cpuMs * 0.85f + workCpuMs * 0.15f;

    g_stats.drawCalls  = g_curDraws.exchange(0, std::memory_order_relaxed);
    g_stats.dispatches = g_curDispatches.exchange(0, std::memory_order_relaxed);
    g_stats.cmdLists   = g_curCmdLists.exchange(0, std::memory_order_relaxed);
    g_stats.psoCreatedTotal = g_totalPSOs.load(std::memory_order_relaxed);
    g_stats.samplersPatched = g_samplersPatched.load(std::memory_order_relaxed);
    g_stats.rootSigsPatched = g_rootSigsPatched.load(std::memory_order_relaxed);

    if ((g_stats.frameCount % 15 == 0) && g_frameTimeCount >= 20) {
        float tmp[120];
        memcpy(tmp, g_frameTimesMs, g_frameTimeCount * sizeof(float));
        std::sort(tmp, tmp + g_frameTimeCount);
        int idx99 = std::min(g_frameTimeCount - 1, (int)(g_frameTimeCount * 0.99f));
        g_stats.p99FrameMs = tmp[idx99];
        g_stats.onePercentLowFps = (g_stats.p99FrameMs > 0.1f) ? (1000.0f / g_stats.p99FrameMs) : 0.0f;
    }

    uint64_t nowMs = GetTickCount64();
    if (nowMs - g_lastVramTickMs >= 1000) {
        g_lastVramTickMs = nowMs;
        if (g_adapter3) {
            DXGI_QUERY_VIDEO_MEMORY_INFO memInfo = {};
            if (SUCCEEDED(g_adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memInfo))) {
                g_stats.usedVramMB   = memInfo.CurrentUsage / (1024ULL * 1024ULL);
                g_stats.budgetVramMB = memInfo.Budget / (1024ULL * 1024ULL);
            }
        }
        TempSnapshot ts = g_tempMon.GetSnapshot();
        g_stats.gpuTempC     = ts.gpuC;
        g_stats.cpuTempC     = ts.cpuC;
        g_stats.gpuTempValid = ts.gpuValid;
        g_stats.cpuTempValid = ts.cpuValid;
    }

    bool in3DScene = (g_stats.drawCalls >= 100);

    // Accumulate concise session summary (gameplay frames only!)
    if (in3DScene && g_stats.gpuMs > 0.5f) {
        if (!g_session.gameplayStarted) {
            g_session.gameplayStarted = true;
            g_session.psoAtGameplayStart = g_stats.psoCreatedTotal;
        }
        ++g_session.gameplayFrames;
        if (g_stats.fps >= 29.0f) ++g_session.framesGe29;
        else if (g_stats.fps >= 25.0f) ++g_session.frames25to29;
        else ++g_session.framesLt25;
        g_session.sumFrameMs += rawFrameMs;
        g_session.sumGpuMs += g_stats.gpuMs;
        if (g_stats.gpuMs > g_session.maxGpuMs) g_session.maxGpuMs = g_stats.gpuMs;
        g_session.sumScale += g_drsScale;
        if (g_drsScale < g_session.minScale) g_session.minScale = g_drsScale;
        if (g_drsScale > g_session.maxScale) g_session.maxScale = g_drsScale;
        uint32_t framePsoDelta = (g_stats.psoCreatedTotal >= g_session.lastFramePso) ? (g_stats.psoCreatedTotal - g_session.lastFramePso) : 0;
        g_session.lastFramePso = g_stats.psoCreatedTotal;
        if (rawFrameMs > 42.0f) {
            ++g_session.hitchTotal;
            if (framePsoDelta > 0) ++g_session.hitchWithPso;
            else if (g_stats.gpuMs > 34.0f) ++g_session.hitchGpuHeavy;
            else ++g_session.hitchCpuOrWait;
        }
    }

    // Smooth GPU load pressure [0.0 .. 1.0] driving adaptive SmartWorldCull, SafeSmartLOD & FXAA shedding
    // (0.0 when ActiveGPU <= 25.0ms, ramps smoothly to 1.0 by 31.5ms; fast rise, gentle decay -> zero oscillation!)
    static float s_gpuPressure = 0.0f;
    if (g_cfg.preset != 0 && in3DScene && g_stats.gpuMs > 0.5f) {
        float targetP = std::clamp((g_stats.gpuMs - 25.0f) / 6.5f, 0.0f, 1.0f);
        float alpha = (targetP > s_gpuPressure) ? 0.18f : 0.04f;
        s_gpuPressure = s_gpuPressure + (targetP - s_gpuPressure) * alpha;
    } else if (g_cfg.preset == 0) {
        s_gpuPressure = 0.0f;
    }
    SetRE8GpuPressure(s_gpuPressure);

    // Hysteresis-protected Smart DRS (manual F3 opt-in; long cooldown avoids RT-rebuild thrashing!)
    bool drsChanged = false;
    if (g_cfg.preset != 0 && g_cfg.drsEnable && g_stats.frameCount > 45 && in3DScene) {
        if (g_drsCooldown > 0) {
            --g_drsCooldown;
        } else if (g_stats.gpuMs > 0.5f) {
            float loadMs = g_stats.gpuMs;
            float hiThresh = g_cfg.drsTargetMs + 2.5f;
            float loThresh = g_cfg.drsTargetMs - 5.5f;

            if (loadMs > hiThresh) {
                ++g_drsOverCount;
                g_drsUnderCount = 0;
                if (g_drsOverCount >= 12 && g_drsScale > g_cfg.drsMinScale + 0.005f) {
                    float step = (loadMs > 34.0f) ? 0.05f : 0.03f;
                    g_drsScale = std::max(g_cfg.drsMinScale, g_drsScale - step);
                    g_drsOverCount = 0;
                    g_drsCooldown = 45;
                    drsChanged = true;
                }
            } else if (loadMs < loThresh) {
                ++g_drsUnderCount;
                g_drsOverCount = 0;
                if (g_drsUnderCount >= 60 && g_drsScale < g_cfg.drsMaxScale - 0.005f) {
                    float step = 0.03f;
                    g_drsScale = std::min(g_cfg.drsMaxScale, g_drsScale + step);
                    g_drsUnderCount = 0;
                    g_drsCooldown = 60;
                    drsChanged = true;
                }
            } else {
                g_drsOverCount = 0;
                g_drsUnderCount = 0;
            }
        }
    } else if (!g_cfg.drsEnable) {
        g_drsScale = g_cfg.renderScale;
    }

    bool dirty = g_configDirty.exchange(false) || drsChanged;
    UpdateRE8EnginePerFrame(g_drsScale, dirty);

    // Non-spammy Deep Profiler triggers:
    // 1) One clean baseline profile ~4s after entering gameplay
    if (!g_baselineProfileDone && in3DScene) {
        if (++g_gameplayStableCounter >= 120) {
            g_baselineProfileDone = true;
            RequestDeepProfile("GAMEPLAY_BASELINE");
        }
    }
    // 2) Up to 6 automatic Drop Event profiles (when FPS < 27.5 or ActiveGPU > 32ms for 1.5s, 15s cooldown!)
    if (g_cfg.autoProfileDrops && in3DScene && g_baselineProfileDone && g_dropProfilesLogged < 6) {
        if (g_stats.fps < 27.5f || g_stats.gpuMs > 32.0f) {
            ++g_dropStreakFrames;
            if (g_dropStreakFrames >= 45 &&
                (nowMs - g_lastDropProfileTickMs >= (uint64_t)g_cfg.dropProfileCooldownSec * 1000ULL)) {
                g_lastDropProfileTickMs = nowMs;
                g_dropStreakFrames = 0;
                ++g_dropProfilesLogged;
                char lbl[48];
                snprintf(lbl, sizeof(lbl), "FPS_DROP_#%d", g_dropProfilesLogged);
                RequestDeepProfile(lbl);
            }
        } else {
            g_dropStreakFrames = 0;
        }
    }
}

static void RunHybridFramePacer() {
    if (!g_cfg.frameCapEnable || g_cfg.targetFps <= 0.0f) {
        QueryPerformanceCounter(&g_lastFrameEndQpc);
        return;
    }
    double targetSec = 1.0 / (double)g_cfg.targetFps;
    double freq = (double)g_qpcFreq.QuadPart;
    LONGLONG targetTicks = static_cast<LONGLONG>(targetSec * freq);
    LONGLONG deadline = g_lastFrameEndQpc.QuadPart + targetTicks;

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (now.QuadPart >= deadline) {
        g_lastFrameEndQpc = now;
        return;
    }

    double remMs = (double)(deadline - now.QuadPart) * 1000.0 / freq;
    if (remMs > 2.0) {
        DWORD sleepMs = static_cast<DWORD>(remMs - 1.5);
        if (sleepMs > 0) Sleep(sleepMs);
    }
    do {
        YieldProcessor();
        QueryPerformanceCounter(&now);
    } while (now.QuadPart < deadline);

    g_lastFrameEndQpc.QuadPart = deadline;
}

// =========================================================================
// DX12 Sampler Bandwidth Optimizer
// =========================================================================
static bool IsWorldMaterialSampler(D3D12_FILTER filter, D3D12_TEXTURE_ADDRESS_MODE u, D3D12_TEXTURE_ADDRESS_MODE v) {
    if (D3D12_DECODE_FILTER_REDUCTION(filter) != D3D12_FILTER_REDUCTION_TYPE_STANDARD) return false;
    bool isAniso = D3D12_DECODE_IS_ANISOTROPIC_FILTER(filter);
    bool isWrap  = (u == D3D12_TEXTURE_ADDRESS_MODE_WRAP && v == D3D12_TEXTURE_ADDRESS_MODE_WRAP);
    return isAniso || isWrap;
}

static bool PatchSamplerFilterAndBias(D3D12_FILTER& filter, UINT& maxAniso, FLOAT& mipBias,
                                      D3D12_TEXTURE_ADDRESS_MODE u, D3D12_TEXTURE_ADDRESS_MODE v) {
    if (g_cfg.preset == 0) return false;
    bool changed = false;
    // Evaluate before downgrading filter so originally-Anisotropic CLAMP world samplers also qualify!
    bool isWorldMat = IsWorldMaterialSampler(filter, u, v);

    if (D3D12_DECODE_FILTER_REDUCTION(filter) == D3D12_FILTER_REDUCTION_TYPE_STANDARD) {
        if (g_cfg.forceBilinearSamplers &&
            (D3D12_DECODE_IS_ANISOTROPIC_FILTER(filter) || filter == D3D12_FILTER_MIN_MAG_MIP_LINEAR)) {
            filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            maxAniso = 1;
            changed = true;
        } else if (g_cfg.capAnisoToTrilinear && D3D12_DECODE_IS_ANISOTROPIC_FILTER(filter)) {
            filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            maxAniso = 1;
            changed = true;
        }
    }

    if (g_cfg.worldMipLodBias > 0.01f && isWorldMat) {
        mipBias = std::min(mipBias + g_cfg.worldMipLodBias, 4.0f);
        changed = true;
    }
    return changed;
}

// =========================================================================
// Hooked DX12 & DXGI Functions
// =========================================================================
HRESULT STDMETHODCALLTYPE hk_CmdReset(ID3D12GraphicsCommandList* self, ID3D12CommandAllocator* alloc, ID3D12PipelineState* pso) {
    if (g_deepState.load(std::memory_order_relaxed) == (int)DeepState::Capturing &&
        !g_insideModSubmit.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
        if (auto* rec = FindOrAddCmdTrackLocked(self)) {
            rec->curPso = pso;
            rec->draws = 0; rec->indirects = 0; rec->dispatches = 0;
            rec->preDraws = 0; rec->preIndirects = 0; rec->preDispatches = 0;
            rec->vpCount = 0; rec->lastVpW = 0; rec->lastVpH = 0; rec->lastPhase = 0;
            rec->curOmNumRts = 0; rec->curOmHasDsv = 0; rec->lastStampIdx = -1;
        }
    }
    return g_origCmdReset(self, alloc, pso);
}

static int EnsureWorkStampLocked(ID3D12GraphicsCommandList* self, CmdListStats* rec, uint8_t desiredPhase,
                                 uint32_t gx = 0, uint32_t gy = 0, uint32_t gz = 0) {
    if (!rec) return -1;
    bool needNew = true;
    if (rec->lastStampIdx >= 0 && rec->lastStampIdx < g_deepVpStampCount) {
        const DeepVpStamp& cur = g_deepVpStamps[rec->lastStampIdx];
        if (cur.cmd == self &&
            cur.w == rec->lastVpW &&
            cur.h == rec->lastVpH &&
            cur.phase == desiredPhase &&
            cur.pso == rec->curPso &&
            (desiredPhase == 1 || (cur.omNumRts == rec->curOmNumRts && cur.omHasDsv == rec->curOmHasDsv))) {
            // For Compute, also split distinct dispatch grids while plenty of timestamp slots remain
            bool gridDiff = (desiredPhase == 1 && (cur.gx != gx || cur.gy != gy || cur.gz != gz) &&
                             g_deepVpStampCount < (kMaxIntraTs - 256));
            if (!gridDiff) needNew = false;
        }
    }
    if (!needNew) return -1;
    if (g_deepAcceptIntra.load(std::memory_order_acquire) &&
        g_hud.deepReady && g_hud.deepTsHeap && g_deepVpStampCount < kMaxIntraTs &&
        self->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        int idx = g_deepVpStampCount++;
        int stampSlot = kMaxDeepTs + idx;
        DeepVpStamp& st = g_deepVpStamps[idx];
        st = {};
        st.cmd      = self;
        st.pso      = rec->curPso;
        st.tsIdx    = static_cast<uint16_t>(stampSlot);
        st.w        = rec->lastVpW;
        st.h        = rec->lastVpH;
        st.phase    = desiredPhase;
        st.omNumRts = rec->curOmNumRts;
        st.omHasDsv = rec->curOmHasDsv;
        st.gx       = gx;
        st.gy       = gy;
        st.gz       = gz;
        rec->lastStampIdx = idx;
        rec->lastPhase = desiredPhase;
        return stampSlot;
    }
    return -1;
}

void STDMETHODCALLTYPE hk_SetPipelineState(ID3D12GraphicsCommandList* self, ID3D12PipelineState* pso) {
    if (g_deepState.load(std::memory_order_relaxed) == (int)DeepState::Capturing &&
        !g_insideModSubmit.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
        if (auto* rec = FindOrAddCmdTrackLocked(self)) {
            rec->curPso = pso;
        }
    }
    g_origSetPipelineState(self, pso);
}

void STDMETHODCALLTYPE hk_OMSetRenderTargets(ID3D12GraphicsCommandList* self, UINT numRTVs,
                                             const D3D12_CPU_DESCRIPTOR_HANDLE* pRTVs, BOOL singleHandle,
                                             const D3D12_CPU_DESCRIPTOR_HANDLE* pDSV) {
    if (g_deepState.load(std::memory_order_relaxed) == (int)DeepState::Capturing &&
        !g_insideModSubmit.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
        if (auto* rec = FindOrAddCmdTrackLocked(self)) {
            rec->curOmNumRts = static_cast<uint8_t>(numRTVs > 8 ? 8 : numRTVs);
            rec->curOmHasDsv = (pDSV != nullptr) ? 1u : 0u;
        }
    }
    g_origOMSetRenderTargets(self, numRTVs, pRTVs, singleHandle, pDSV);
}

void STDMETHODCALLTYPE hk_DrawInstanced(ID3D12GraphicsCommandList* self, UINT vc, UINT ic, UINT sv, UINT si) {
    if (!g_insideModSubmit.load(std::memory_order_relaxed)) {
        g_curDraws.fetch_add(1, std::memory_order_relaxed);
        if (g_deepState.load(std::memory_order_relaxed) == (int)DeepState::Capturing) {
            int stampSlot = -1;
            {
                std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
                if (auto* rec = FindOrAddCmdTrackLocked(self)) {
                    stampSlot = EnsureWorkStampLocked(self, rec, 0);
                    ++rec->draws;
                    if (rec->lastStampIdx >= 0 && rec->lastStampIdx < g_deepVpStampCount)
                        ++g_deepVpStamps[rec->lastStampIdx].draws;
                    else
                        ++rec->preDraws;
                }
            }
            if (stampSlot >= 0) {
                self->EndQuery(g_hud.deepTsHeap, D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(stampSlot));
            }
        }
    }
    g_origDrawInstanced(self, vc, ic, sv, si);
}

void STDMETHODCALLTYPE hk_DrawIndexedInstanced(ID3D12GraphicsCommandList* self, UINT ic, UINT insc, UINT si, INT bvl, UINT sil) {
    if (!g_insideModSubmit.load(std::memory_order_relaxed)) {
        g_curDraws.fetch_add(1, std::memory_order_relaxed);
        if (g_deepState.load(std::memory_order_relaxed) == (int)DeepState::Capturing) {
            int stampSlot = -1;
            {
                std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
                if (auto* rec = FindOrAddCmdTrackLocked(self)) {
                    stampSlot = EnsureWorkStampLocked(self, rec, 0);
                    ++rec->draws;
                    if (rec->lastStampIdx >= 0 && rec->lastStampIdx < g_deepVpStampCount)
                        ++g_deepVpStamps[rec->lastStampIdx].draws;
                    else
                        ++rec->preDraws;
                }
            }
            if (stampSlot >= 0) {
                self->EndQuery(g_hud.deepTsHeap, D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(stampSlot));
            }
        }
    }
    g_origDrawIndexed(self, ic, insc, si, bvl, sil);
}

void STDMETHODCALLTYPE hk_Dispatch(ID3D12GraphicsCommandList* self, UINT x, UINT y, UINT z) {
    if (!g_insideModSubmit.load(std::memory_order_relaxed)) {
        g_curDispatches.fetch_add(1, std::memory_order_relaxed);
        if (g_deepState.load(std::memory_order_relaxed) == (int)DeepState::Capturing) {
            int stampSlot = -1;
            {
                std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
                if (auto* rec = FindOrAddCmdTrackLocked(self)) {
                    stampSlot = EnsureWorkStampLocked(self, rec, 1, x, y, z);
                    ++rec->dispatches;
                    if (rec->lastStampIdx >= 0 && rec->lastStampIdx < g_deepVpStampCount) {
                        auto& st = g_deepVpStamps[rec->lastStampIdx];
                        ++st.dispatches;
                        if (x * std::max(1u, y) > st.gx * std::max(1u, st.gy)) {
                            st.gx = x; st.gy = y; st.gz = z;
                        }
                    } else {
                        ++rec->preDispatches;
                    }
                }
            }
            if (stampSlot >= 0) {
                self->EndQuery(g_hud.deepTsHeap, D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(stampSlot));
            }
        }
    }
    g_origDispatch(self, x, y, z);
}

void STDMETHODCALLTYPE hk_RSSetViewports(ID3D12GraphicsCommandList* self, UINT numVps, const D3D12_VIEWPORT* vps) {
    if (g_deepState.load(std::memory_order_relaxed) == (int)DeepState::Capturing &&
        !g_insideModSubmit.load(std::memory_order_relaxed) && numVps > 0 && vps) {
        uint16_t vw = static_cast<uint16_t>(vps[0].Width + 0.5f);
        uint16_t vh = static_cast<uint16_t>(vps[0].Height + 0.5f);
        std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
        if (auto* rec = FindOrAddCmdTrackLocked(self)) {
            AddUniqueVp(rec->vpW, rec->vpH, rec->vpCount, vw, vh);
            if (vw > 0 && vh > 0) {
                rec->lastVpW = vw;
                rec->lastVpH = vh;
            }
        }
    }
    g_origRSSetViewports(self, numVps, vps);
}

void STDMETHODCALLTYPE hk_ExecuteIndirect(ID3D12GraphicsCommandList* self, ID3D12CommandSignature* cs, UINT maxCnt,
                                          ID3D12Resource* argBuf, UINT64 argOff, ID3D12Resource* cntBuf, UINT64 cntOff) {
    if (!g_insideModSubmit.load(std::memory_order_relaxed)) {
        g_curDraws.fetch_add(1, std::memory_order_relaxed);
        if (g_deepState.load(std::memory_order_relaxed) == (int)DeepState::Capturing) {
            int stampSlot = -1;
            {
                std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
                if (auto* rec = FindOrAddCmdTrackLocked(self)) {
                    stampSlot = EnsureWorkStampLocked(self, rec, 0);
                    ++rec->indirects;
                    if (rec->lastStampIdx >= 0 && rec->lastStampIdx < g_deepVpStampCount)
                        ++g_deepVpStamps[rec->lastStampIdx].indirects;
                    else
                        ++rec->preIndirects;
                }
            }
            if (stampSlot >= 0) {
                self->EndQuery(g_hud.deepTsHeap, D3D12_QUERY_TYPE_TIMESTAMP, static_cast<UINT>(stampSlot));
            }
        }
    }
    g_origExecuteIndirect(self, cs, maxCnt, argBuf, argOff, cntBuf, cntOff);
}

void STDMETHODCALLTYPE hk_ExecuteCommandLists(ID3D12CommandQueue* self, UINT numLists, ID3D12CommandList* const* lists) {
    if (!g_insideModSubmit.load(std::memory_order_relaxed)) {
        g_curCmdLists.fetch_add(numLists, std::memory_order_relaxed);
        if (self == g_presentQueue) {
            if (!g_frameGpuStarted.exchange(true, std::memory_order_acq_rel)) {
                g_hud.MarkFrameGpuStartOnFirstSubmit(g_stats.frameCount);
            }
            // During 1-frame Deep Profile capture, interleave GPU timestamps around EVERY individual command list!
            if (g_deepState.load(std::memory_order_acquire) == (int)DeepState::Capturing &&
                g_hud.deepReady && numLists > 0) {
                int needTs = (int)numLists + 1;
                if (numLists <= 20 &&
                    g_deepEntryCount + (int)numLists <= kMaxDeepEntries &&
                    g_deepTsUsed + needTs <= kMaxDeepTs) {
                    uint16_t batchNum = static_cast<uint16_t>(g_deepBatchIdx++);
                    int baseTs = g_deepTsUsed;
                    g_deepTsUsed += needTs;

                    ID3D12CommandList* wrapped[48];
                    int w = 0;
                    wrapped[w++] = g_hud.deepTsCmd[baseTs];
                    {
                        std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
                        for (UINT i = 0; i < numLists; ++i) {
                            DeepListEntry& ent = g_deepEntries[g_deepEntryCount++];
                            ent = {};
                            ent.cmd      = reinterpret_cast<ID3D12GraphicsCommandList*>(lists[i]);
                            ent.batchIdx = batchNum;
                            ent.listIdx  = static_cast<uint16_t>(i);
                            ent.tsStart  = static_cast<uint16_t>(baseTs + i);
                            ent.tsEnd    = static_cast<uint16_t>(baseTs + i + 1);
                            for (int k = 0; k < kMaxTrackedCmdLists; ++k) {
                                if (g_cmdTrack[k].ptr == lists[i]) {
                                    ent.draws         = g_cmdTrack[k].draws;
                                    ent.indirects     = g_cmdTrack[k].indirects;
                                    ent.dispatches    = g_cmdTrack[k].dispatches;
                                    ent.preDraws      = g_cmdTrack[k].preDraws;
                                    ent.preIndirects  = g_cmdTrack[k].preIndirects;
                                    ent.preDispatches = g_cmdTrack[k].preDispatches;
                                    for (int v = 0; v < g_cmdTrack[k].vpCount; ++v) {
                                        AddUniqueVp(ent.vpW, ent.vpH, ent.vpCount, g_cmdTrack[k].vpW[v], g_cmdTrack[k].vpH[v]);
                                    }
                                    g_cmdTrack[k].curPso = nullptr;
                                    g_cmdTrack[k].draws = 0;
                                    g_cmdTrack[k].indirects = 0;
                                    g_cmdTrack[k].dispatches = 0;
                                    g_cmdTrack[k].preDraws = 0;
                                    g_cmdTrack[k].preIndirects = 0;
                                    g_cmdTrack[k].preDispatches = 0;
                                    g_cmdTrack[k].vpCount = 0;
                                    g_cmdTrack[k].lastVpW = 0;
                                    g_cmdTrack[k].lastVpH = 0;
                                    g_cmdTrack[k].lastPhase = 0;
                                    g_cmdTrack[k].curOmNumRts = 0;
                                    g_cmdTrack[k].curOmHasDsv = 0;
                                    g_cmdTrack[k].lastStampIdx = -1;
                                    break;
                                }
                            }
                            wrapped[w++] = lists[i];
                            wrapped[w++] = g_hud.deepTsCmd[baseTs + i + 1];
                        }
                    }
                    g_origExecuteCommandLists(self, static_cast<UINT>(w), wrapped);
                    return;
                }
            }
        }
    }
    g_origExecuteCommandLists(self, numLists, lists);
}

void STDMETHODCALLTYPE hk_CreateSampler(ID3D12Device* self, const D3D12_SAMPLER_DESC* pDesc, D3D12_CPU_DESCRIPTOR_HANDLE dest) {
    if (pDesc) {
        D3D12_SAMPLER_DESC mod = *pDesc;
        if (PatchSamplerFilterAndBias(mod.Filter, mod.MaxAnisotropy, mod.MipLODBias, mod.AddressU, mod.AddressV)) {
            g_samplersPatched.fetch_add(1, std::memory_order_relaxed);
            g_origCreateSampler(self, &mod, dest);
            return;
        }
    }
    g_origCreateSampler(self, pDesc, dest);
}

HRESULT STDMETHODCALLTYPE hk_CreateGraphicsPSO(ID3D12Device* self, const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** pp) {
    g_totalPSOs.fetch_add(1, std::memory_order_relaxed);
    HRESULT hr = g_origCreateGraphicsPSO(self, desc, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp && desc) {
        PsoMeta meta;
        InspectGraphicsPsoSafe(desc, meta);
        std::lock_guard<std::mutex> lk(g_psoMetaMutex);
        g_psoMeta[static_cast<ID3D12PipelineState*>(*pp)] = meta;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_CreateComputePSO(ID3D12Device* self, const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** pp) {
    g_totalPSOs.fetch_add(1, std::memory_order_relaxed);
    HRESULT hr = g_origCreateComputePSO(self, desc, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp && desc) {
        PsoMeta meta;
        InspectComputePsoSafe(desc, meta);
        std::lock_guard<std::mutex> lk(g_psoMetaMutex);
        g_psoMeta[static_cast<ID3D12PipelineState*>(*pp)] = meta;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_CreatePipelineState(ID3D12Device2* self, const D3D12_PIPELINE_STATE_STREAM_DESC* desc, REFIID riid, void** pp) {
    g_totalPSOs.fetch_add(1, std::memory_order_relaxed);
    HRESULT hr = g_origCreatePipelineState(self, desc, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp && desc) {
        PsoMeta meta;
        InspectStreamPsoSafe(desc, meta);
        std::lock_guard<std::mutex> lk(g_psoMetaMutex);
        g_psoMeta[static_cast<ID3D12PipelineState*>(*pp)] = meta;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_LoadGraphicsPipeline(ID3D12PipelineLibrary* self, LPCWSTR pName,
                                                  const D3D12_GRAPHICS_PIPELINE_STATE_DESC* desc, REFIID riid, void** pp) {
    HRESULT hr = g_origLoadGraphicsPipe(self, pName, desc, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp && desc) {
        PsoMeta meta;
        InspectGraphicsPsoSafe(desc, meta);
        std::lock_guard<std::mutex> lk(g_psoMetaMutex);
        g_psoMeta[static_cast<ID3D12PipelineState*>(*pp)] = meta;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_LoadComputePipeline(ID3D12PipelineLibrary* self, LPCWSTR pName,
                                                 const D3D12_COMPUTE_PIPELINE_STATE_DESC* desc, REFIID riid, void** pp) {
    HRESULT hr = g_origLoadComputePipe(self, pName, desc, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp && desc) {
        PsoMeta meta;
        InspectComputePsoSafe(desc, meta);
        std::lock_guard<std::mutex> lk(g_psoMetaMutex);
        g_psoMeta[static_cast<ID3D12PipelineState*>(*pp)] = meta;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_LoadPipeline(ID3D12PipelineLibrary1* self, LPCWSTR pName,
                                          const D3D12_PIPELINE_STATE_STREAM_DESC* desc, REFIID riid, void** pp) {
    HRESULT hr = g_origLoadPipeline(self, pName, desc, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp && desc) {
        PsoMeta meta;
        InspectStreamPsoSafe(desc, meta);
        std::lock_guard<std::mutex> lk(g_psoMetaMutex);
        g_psoMeta[static_cast<ID3D12PipelineState*>(*pp)] = meta;
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_CreatePipelineLibrary(ID3D12Device1* self, const void* pBlob, SIZE_T blobLen, REFIID riid, void** pp) {
    HRESULT hr = g_origCreatePipelineLib(self, pBlob, blobLen, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp) {
        ID3D12PipelineLibrary* lib = nullptr;
        if (SUCCEEDED(reinterpret_cast<IUnknown*>(*pp)->QueryInterface(IID_PPV_ARGS(&lib))) && lib) {
            if (!g_origLoadGraphicsPipe) {
                if (auto o = HookVTable(lib, 9, reinterpret_cast<void*>(&hk_LoadGraphicsPipeline)))
                    g_origLoadGraphicsPipe = reinterpret_cast<FnLoadGraphicsPipeline>(o);
            }
            if (!g_origLoadComputePipe) {
                if (auto o = HookVTable(lib, 10, reinterpret_cast<void*>(&hk_LoadComputePipeline)))
                    g_origLoadComputePipe = reinterpret_cast<FnLoadComputePipeline>(o);
            }
            lib->Release();
        }
        ID3D12PipelineLibrary1* lib1 = nullptr;
        if (SUCCEEDED(reinterpret_cast<IUnknown*>(*pp)->QueryInterface(IID_PPV_ARGS(&lib1))) && lib1) {
            if (!g_origLoadPipeline) {
                if (auto o = HookVTable(lib1, 13, reinterpret_cast<void*>(&hk_LoadPipeline)))
                    g_origLoadPipeline = reinterpret_cast<FnLoadPipeline>(o);
            }
            lib1->Release();
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_CreateCommandList(ID3D12Device* self, UINT mask, D3D12_COMMAND_LIST_TYPE type,
                                               ID3D12CommandAllocator* alloc, ID3D12PipelineState* pso, REFIID riid, void** pp) {
    HRESULT hr = g_origCreateCommandList(self, mask, type, alloc, pso, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp && type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        if (!g_origDrawInstanced) {
            if (auto o = HookVTable(*pp, 10, reinterpret_cast<void*>(&hk_CmdReset)))
                g_origCmdReset = reinterpret_cast<FnCmdReset>(o);
            if (auto o = HookVTable(*pp, 12, reinterpret_cast<void*>(&hk_DrawInstanced)))
                g_origDrawInstanced = reinterpret_cast<FnDrawInstanced>(o);
            if (auto o = HookVTable(*pp, 13, reinterpret_cast<void*>(&hk_DrawIndexedInstanced)))
                g_origDrawIndexed = reinterpret_cast<FnDrawIndexedInstanced>(o);
            if (auto o = HookVTable(*pp, 14, reinterpret_cast<void*>(&hk_Dispatch)))
                g_origDispatch = reinterpret_cast<FnDispatch>(o);
            if (auto o = HookVTable(*pp, 21, reinterpret_cast<void*>(&hk_RSSetViewports)))
                g_origRSSetViewports = reinterpret_cast<FnRSSetViewports>(o);
            if (auto o = HookVTable(*pp, 25, reinterpret_cast<void*>(&hk_SetPipelineState)))
                g_origSetPipelineState = reinterpret_cast<FnSetPipelineState>(o);
            if (auto o = HookVTable(*pp, 46, reinterpret_cast<void*>(&hk_OMSetRenderTargets)))
                g_origOMSetRenderTargets = reinterpret_cast<FnOMSetRenderTargets>(o);
            if (auto o = HookVTable(*pp, 59, reinterpret_cast<void*>(&hk_ExecuteIndirect)))
                g_origExecuteIndirect = reinterpret_cast<FnExecuteIndirect>(o);
        }
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_CreateCommandQueue(ID3D12Device* self, const D3D12_COMMAND_QUEUE_DESC* desc, REFIID riid, void** pp) {
    HRESULT hr = g_origCreateCommandQueue(self, desc, riid, pp);
    if (SUCCEEDED(hr) && pp && *pp && desc && desc->Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        if (!g_origExecuteCommandLists) {
            if (auto o = HookVTable(*pp, 10, reinterpret_cast<void*>(&hk_ExecuteCommandLists)))
                g_origExecuteCommandLists = reinterpret_cast<FnExecuteCommandLists>(o);
        }
    }
    return hr;
}

HRESULT WINAPI hk_D3D12SerializeRootSignature(const D3D12_ROOT_SIGNATURE_DESC* pRootSig,
                                              D3D_ROOT_SIGNATURE_VERSION version, ID3DBlob** ppBlob, ID3DBlob** ppErr) {
    if (pRootSig && pRootSig->NumStaticSamplers > 0 && pRootSig->pStaticSamplers) {
        D3D12_ROOT_SIGNATURE_DESC copy = *pRootSig;
        std::vector<D3D12_STATIC_SAMPLER_DESC> samps(pRootSig->pStaticSamplers,
                                                     pRootSig->pStaticSamplers + pRootSig->NumStaticSamplers);
        bool any = false;
        for (auto& s : samps) {
            if (PatchSamplerFilterAndBias(s.Filter, s.MaxAnisotropy, s.MipLODBias, s.AddressU, s.AddressV))
                any = true;
        }
        if (any) {
            g_rootSigsPatched.fetch_add(1, std::memory_order_relaxed);
            copy.pStaticSamplers = samps.data();
            return g_origSerializeRS(&copy, version, ppBlob, ppErr);
        }
    }
    return g_origSerializeRS(pRootSig, version, ppBlob, ppErr);
}

HRESULT WINAPI hk_D3D12SerializeVersionedRootSignature(const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* pRootSig,
                                                       ID3DBlob** ppBlob, ID3DBlob** ppErr) {
    if (pRootSig) {
        if (pRootSig->Version == D3D_ROOT_SIGNATURE_VERSION_1_0 &&
            pRootSig->Desc_1_0.NumStaticSamplers > 0 && pRootSig->Desc_1_0.pStaticSamplers) {
            D3D12_VERSIONED_ROOT_SIGNATURE_DESC copy = *pRootSig;
            std::vector<D3D12_STATIC_SAMPLER_DESC> samps(pRootSig->Desc_1_0.pStaticSamplers,
                pRootSig->Desc_1_0.pStaticSamplers + pRootSig->Desc_1_0.NumStaticSamplers);
            bool any = false;
            for (auto& s : samps) {
                if (PatchSamplerFilterAndBias(s.Filter, s.MaxAnisotropy, s.MipLODBias, s.AddressU, s.AddressV))
                    any = true;
            }
            if (any) {
                g_rootSigsPatched.fetch_add(1, std::memory_order_relaxed);
                copy.Desc_1_0.pStaticSamplers = samps.data();
                return g_origSerializeVRS(&copy, ppBlob, ppErr);
            }
        } else if (pRootSig->Version == D3D_ROOT_SIGNATURE_VERSION_1_1 &&
                   pRootSig->Desc_1_1.NumStaticSamplers > 0 && pRootSig->Desc_1_1.pStaticSamplers) {
            D3D12_VERSIONED_ROOT_SIGNATURE_DESC copy = *pRootSig;
            std::vector<D3D12_STATIC_SAMPLER_DESC> samps(pRootSig->Desc_1_1.pStaticSamplers,
                pRootSig->Desc_1_1.pStaticSamplers + pRootSig->Desc_1_1.NumStaticSamplers);
            bool any = false;
            for (auto& s : samps) {
                if (PatchSamplerFilterAndBias(s.Filter, s.MaxAnisotropy, s.MipLODBias, s.AddressU, s.AddressV))
                    any = true;
            }
            if (any) {
                g_rootSigsPatched.fetch_add(1, std::memory_order_relaxed);
                copy.Desc_1_1.pStaticSamplers = samps.data();
                return g_origSerializeVRS(&copy, ppBlob, ppErr);
            }
        }
    }
    return g_origSerializeVRS(pRootSig, ppBlob, ppErr);
}

HRESULT WINAPI hk_D3D12CreateDevice(IUnknown* pAdapter, D3D_FEATURE_LEVEL minFL, REFIID riid, void** ppDevice) {
    HRESULT hr = g_origD3D12CreateDevice(pAdapter, minFL, riid, ppDevice);
    if (SUCCEEDED(hr) && ppDevice && *ppDevice) {
        ID3D12Device* dev = nullptr;
        if (SUCCEEDED(reinterpret_cast<IUnknown*>(*ppDevice)->QueryInterface(IID_PPV_ARGS(&dev))) && dev) {
            if (!g_device) {
                g_device = dev;
                if (pAdapter && !g_adapter3) {
                    pAdapter->QueryInterface(IID_PPV_ARGS(&g_adapter3));
                    if (g_adapter3) {
                        DXGI_ADAPTER_DESC1 ad = {};
                        if (SUCCEEDED(g_adapter3->GetDesc1(&ad))) {
                            g_tempMon.SetAdapter(ad.AdapterLuid, ad.VendorId,
                                ad.DedicatedVideoMemory <= 512ULL * 1024ULL * 1024ULL);
                            LogInfo("GPU Adapter: %ls (DedVRAM=%lluMB Shared=%lluMB)",
                                ad.Description,
                                (unsigned long long)(ad.DedicatedVideoMemory / (1024ULL * 1024ULL)),
                                (unsigned long long)(ad.SharedSystemMemory / (1024ULL * 1024ULL)));
                        }
                    }
                }
                if (auto o = HookVTable(dev, 8, reinterpret_cast<void*>(&hk_CreateCommandQueue)))
                    g_origCreateCommandQueue = reinterpret_cast<FnCreateCommandQueue>(o);
                if (auto o = HookVTable(dev, 10, reinterpret_cast<void*>(&hk_CreateGraphicsPSO)))
                    g_origCreateGraphicsPSO = reinterpret_cast<FnCreateGraphicsPSO>(o);
                if (auto o = HookVTable(dev, 11, reinterpret_cast<void*>(&hk_CreateComputePSO)))
                    g_origCreateComputePSO = reinterpret_cast<FnCreateComputePSO>(o);
                if (auto o = HookVTable(dev, 12, reinterpret_cast<void*>(&hk_CreateCommandList)))
                    g_origCreateCommandList = reinterpret_cast<FnCreateCommandList>(o);
                if (auto o = HookVTable(dev, 22, reinterpret_cast<void*>(&hk_CreateSampler)))
                    g_origCreateSampler = reinterpret_cast<FnCreateSampler>(o);
                ID3D12Device1* dev1 = nullptr;
                if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&dev1))) && dev1) {
                    // Verified in re8.exe @ 0x04BD44DE: call [rax+0x160] = slot 44!
                    if (auto o = HookVTable(dev1, 44, reinterpret_cast<void*>(&hk_CreatePipelineLibrary)))
                        g_origCreatePipelineLib = reinterpret_cast<FnCreatePipelineLibrary>(o);
                    dev1->Release();
                }
                ID3D12Device2* dev2 = nullptr;
                if (SUCCEEDED(dev->QueryInterface(IID_PPV_ARGS(&dev2))) && dev2) {
                    // Verified in re8.exe @ 0x04BC20BC: call [rax+0x178] = slot 47!
                    if (auto o = HookVTable(dev2, 47, reinterpret_cast<void*>(&hk_CreatePipelineState)))
                        g_origCreatePipelineState = reinterpret_cast<FnCreatePipelineState>(o);
                    dev2->Release();
                }
            } else {
                dev->Release();
            }
        }
    }
    return hr;
}

static void OnFramePresentBegin(IDXGISwapChain* sc) {
    if (!g_timerInit) {
        QueryPerformanceFrequency(&g_qpcFreq);
        QueryPerformanceCounter(&g_lastFrameEndQpc);
        g_frameStartQpc = g_lastFrameEndQpc;
        timeBeginPeriod(1);
        g_drsScale = g_cfg.renderScale;
        g_tempMon.SetHudVisible(g_cfg.hudMode != HudMode::Off);
        g_tempMon.Start();
        g_timerInit = true;
    }

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float rawFrameMs = static_cast<float>((double)(now.QuadPart - g_frameStartQpc.QuadPart) * 1000.0 / (double)g_qpcFreq.QuadPart);
    float workCpuMs  = static_cast<float>((double)(now.QuadPart - g_lastFrameEndQpc.QuadPart) * 1000.0 / (double)g_qpcFreq.QuadPart);
    g_frameStartQpc = now;

    if (rawFrameMs > 0.1f && rawFrameMs < 1000.0f) {
        UpdateTelemetryAndDRS(rawFrameMs, std::max(0.0f, workCpuMs));
    }
    PollHotkeys();

    g_hud.RenderAndMeasureEnd(sc, g_stats.frameCount);
}

static void OnFramePresentEnd() {
    ++g_stats.frameCount;
    g_frameGpuStarted.store(false, std::memory_order_release);

    // If a 1-frame deep profile is Armed, activate Capturing cleanly for the VERY NEXT frame!
    int armed = (int)DeepState::Armed;
    if (g_hud.deepReady && g_deepState.compare_exchange_strong(armed, (int)DeepState::Capturing)) {
        std::lock_guard<std::mutex> lk(g_cmdTrackMutex);
        for (int i = 0; i < kMaxTrackedCmdLists; ++i) {
            g_cmdTrack[i].curPso = nullptr;
            g_cmdTrack[i].draws = 0;
            g_cmdTrack[i].indirects = 0;
            g_cmdTrack[i].dispatches = 0;
            g_cmdTrack[i].preDraws = 0;
            g_cmdTrack[i].preIndirects = 0;
            g_cmdTrack[i].preDispatches = 0;
            g_cmdTrack[i].vpCount = 0;
            g_cmdTrack[i].lastVpW = 0;
            g_cmdTrack[i].lastVpH = 0;
            g_cmdTrack[i].lastPhase = 0;
            g_cmdTrack[i].curOmNumRts = 0;
            g_cmdTrack[i].curOmHasDsv = 0;
            g_cmdTrack[i].lastStampIdx = -1;
        }
        g_deepEntryCount = 0;
        g_deepVpStampCount = 0;
        g_deepBatchIdx = 0;
        g_deepTsUsed = 0;
        g_deepPsoBefore = g_totalPSOs.load(std::memory_order_relaxed);
        SetRE8CullDiagCapture(true);
        g_deepAcceptIntra.store(true, std::memory_order_release);
    }

    RunHybridFramePacer();
}

HRESULT STDMETHODCALLTYPE hk_Present(IDXGISwapChain* self, UINT syncInterval, UINT flags) {
    OnFramePresentBegin(self);
    UINT useSync = (g_cfg.forceVsyncOff && g_cfg.preset != 0) ? 0 : syncInterval;
    HRESULT hr = g_origPresent(self, useSync, flags);
    OnFramePresentEnd();
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_Present1(IDXGISwapChain1* self, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* params) {
    OnFramePresentBegin(self);
    UINT useSync = (g_cfg.forceVsyncOff && g_cfg.preset != 0) ? 0 : syncInterval;
    HRESULT hr = g_origPresent1(self, useSync, flags, params);
    OnFramePresentEnd();
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_ResizeBuffers(IDXGISwapChain* self, UINT bufCnt, UINT w, UINT h, DXGI_FORMAT fmt, UINT flags) {
    // Only log when resolution actually changes (eliminates ResizeBuffers spam!)
    if (w != g_lastLoggedW || h != g_lastLoggedH) {
        g_lastLoggedW = w;
        g_lastLoggedH = h;
        LogInfo("Display Resolution Changed -> %ux%u (buffers=%u fmt=%d)", w, h, bufCnt, (int)fmt);
    }
    g_hud.ReleaseBackBuffers();
    return g_origResizeBuffers(self, bufCnt, w, h, fmt, flags);
}

static void AttachSwapChain(IUnknown* pDeviceOrQueue, IDXGISwapChain* sc, HWND hwnd) {
    if (!sc) return;
    if (hwnd) g_gameHwnd = hwnd;

    if (pDeviceOrQueue && !g_presentQueue) {
        ID3D12CommandQueue* q = nullptr;
        if (SUCCEEDED(pDeviceOrQueue->QueryInterface(IID_PPV_ARGS(&q))) && q) {
            g_presentQueue = q;
            if (!g_origExecuteCommandLists) {
                if (auto o = HookVTable(q, 10, reinterpret_cast<void*>(&hk_ExecuteCommandLists)))
                    g_origExecuteCommandLists = reinterpret_cast<FnExecuteCommandLists>(o);
            }
        }
    }

    if (g_swapChain3) { g_swapChain3->Release(); g_swapChain3 = nullptr; }
    sc->QueryInterface(IID_PPV_ARGS(&g_swapChain3));

    if (!g_origPresent) {
        if (auto o = HookVTable(sc, 8, reinterpret_cast<void*>(&hk_Present)))
            g_origPresent = reinterpret_cast<FnPresent>(o);
    }
    if (!g_origResizeBuffers) {
        if (auto o = HookVTable(sc, 13, reinterpret_cast<void*>(&hk_ResizeBuffers)))
            g_origResizeBuffers = reinterpret_cast<FnResizeBuffers>(o);
    }
    if (!g_origPresent1 && g_swapChain3) {
        if (auto o = HookVTable(sc, 22, reinterpret_cast<void*>(&hk_Present1)))
            g_origPresent1 = reinterpret_cast<FnPresent1>(o);
    }
}

HRESULT STDMETHODCALLTYPE hk_CreateSwapChain(IDXGIFactory* self, IUnknown* pDev, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** ppSC) {
    HRESULT hr = g_origCreateSwapChain(self, pDev, desc, ppSC);
    if (SUCCEEDED(hr) && ppSC && *ppSC) {
        AttachSwapChain(pDev, *ppSC, desc ? desc->OutputWindow : nullptr);
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE hk_CreateSwapChainForHwnd(IDXGIFactory2* self, IUnknown* pDev, HWND hwnd,
                                                    const DXGI_SWAP_CHAIN_DESC1* desc,
                                                    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fsDesc,
                                                    IDXGIOutput* out, IDXGISwapChain1** ppSC) {
    HRESULT hr = g_origCreateSwapChainHwnd(self, pDev, hwnd, desc, fsDesc, out, ppSC);
    if (SUCCEEDED(hr) && ppSC && *ppSC) {
        AttachSwapChain(pDev, *ppSC, hwnd);
    }
    return hr;
}

static void HookFactoryObject(void* factoryPtr) {
    if (!factoryPtr) return;
    if (!g_origCreateSwapChain) {
        if (auto o = HookVTable(factoryPtr, 10, reinterpret_cast<void*>(&hk_CreateSwapChain)))
            g_origCreateSwapChain = reinterpret_cast<FnCreateSwapChain>(o);
    }
    IDXGIFactory4* f4 = nullptr;
    if (!g_factory4 && SUCCEEDED(reinterpret_cast<IUnknown*>(factoryPtr)->QueryInterface(IID_PPV_ARGS(&f4))) && f4) {
        g_factory4 = f4;
    }
    IDXGIFactory2* f2 = nullptr;
    if (SUCCEEDED(reinterpret_cast<IUnknown*>(factoryPtr)->QueryInterface(IID_PPV_ARGS(&f2))) && f2) {
        if (!g_origCreateSwapChainHwnd) {
            if (auto o = HookVTable(f2, 15, reinterpret_cast<void*>(&hk_CreateSwapChainForHwnd)))
                g_origCreateSwapChainHwnd = reinterpret_cast<FnCreateSwapChainForHwnd>(o);
        }
        f2->Release();
    }
}

HRESULT WINAPI hk_CreateDXGIFactory1(REFIID riid, void** ppFactory) {
    HRESULT hr = g_origCreateDXGIFactory1(riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory) {
        HookFactoryObject(*ppFactory);
    }
    return hr;
}

HRESULT WINAPI hk_CreateDXGIFactory2(UINT flags, REFIID riid, void** ppFactory) {
    HRESULT hr = g_origCreateDXGIFactory2(flags, riid, ppFactory);
    if (SUCCEEDED(hr) && ppFactory && *ppFactory) {
        HookFactoryObject(*ppFactory);
    }
    return hr;
}

FARPROC WINAPI hk_GetProcAddress(HMODULE hMod, LPCSTR lpProcName) {
    FARPROC orig = g_origGetProcAddress(hMod, lpProcName);
    if (!orig || !lpProcName || (reinterpret_cast<uintptr_t>(lpProcName) <= 0xFFFF)) {
        return orig;
    }
    if (strcmp(lpProcName, "D3D12CreateDevice") == 0) {
        g_origD3D12CreateDevice = reinterpret_cast<FnD3D12CreateDevice>(orig);
        return reinterpret_cast<FARPROC>(&hk_D3D12CreateDevice);
    }
    if (strcmp(lpProcName, "D3D12SerializeVersionedRootSignature") == 0) {
        g_origSerializeVRS = reinterpret_cast<FnD3D12SerializeVRS>(orig);
        return reinterpret_cast<FARPROC>(&hk_D3D12SerializeVersionedRootSignature);
    }
    if (strcmp(lpProcName, "D3D12SerializeRootSignature") == 0) {
        g_origSerializeRS = reinterpret_cast<FnD3D12SerializeRS>(orig);
        return reinterpret_cast<FARPROC>(&hk_D3D12SerializeRootSignature);
    }
    if (strcmp(lpProcName, "CreateDXGIFactory2") == 0) {
        g_origCreateDXGIFactory2 = reinterpret_cast<FnCreateDXGIFactory2>(orig);
        return reinterpret_cast<FARPROC>(&hk_CreateDXGIFactory2);
    }
    if (strcmp(lpProcName, "CreateDXGIFactory1") == 0) {
        g_origCreateDXGIFactory1 = reinterpret_cast<FnCreateDXGIFactory1>(orig);
        return reinterpret_cast<FARPROC>(&hk_CreateDXGIFactory1);
    }
    return orig;
}

} // namespace

void InitDX12Hooks() {
    HMODULE exe = GetModuleHandleA(nullptr);
    g_origCreateDXGIFactory1 = reinterpret_cast<FnCreateDXGIFactory1>(
        HookIAT(exe, "dxgi.dll", "CreateDXGIFactory1", reinterpret_cast<void*>(&hk_CreateDXGIFactory1)));
    g_origGetProcAddress = reinterpret_cast<FnGetProcAddress>(
        HookIAT(exe, "KERNEL32.dll", "GetProcAddress", reinterpret_cast<void*>(&hk_GetProcAddress)));
}

void ShutdownDX12Hooks() {
    g_tempMon.SignalStopNoWait();
    if (g_session.gameplayFrames > 0) {
        double n = (double)g_session.gameplayFrames;
        double avgFms = g_session.sumFrameMs / n;
        double avgFps = (avgFms > 0.1) ? (1000.0 / avgFms) : 0.0;
        double avgGpu = g_session.sumGpuMs / n;
        double avgSc  = g_session.sumScale / n;
        double pct30  = 100.0 * (double)g_session.framesGe29 / n;
        double pctMid = 100.0 * (double)g_session.frames25to29 / n;
        double pctLow = 100.0 * (double)g_session.framesLt25 / n;
        uint32_t endPso = g_totalPSOs.load(std::memory_order_relaxed);
        uint32_t newPso = (endPso >= g_session.psoAtGameplayStart) ? (endPso - g_session.psoAtGameplayStart) : 0;

        LogInfo("================ SESSION SUMMARY ================");
        LogInfo("Gameplay Frames: %llu | Avg FPS: %.2f (%.2fms) | >=29fps: %.1f%% | 25-29fps: %.1f%% | <25fps: %.1f%%",
            (unsigned long long)g_session.gameplayFrames, avgFps, avgFms, pct30, pctMid, pctLow);
        LogInfo("Active GPU: Avg=%.2fms Max=%.2fms | Scale: Avg=%.2f [Min=%.2f Max=%.2f] | Gameplay PSOs Compiled: +%u",
            avgGpu, g_session.maxGpuMs, avgSc, g_session.minScale, g_session.maxScale, newPso);
        LogInfo("Brief Hitches (>42ms/<24fps): %u frames (PSO=%u | GPU>34ms=%u | CPU/Stream=%u)",
            g_session.hitchTotal, g_session.hitchWithPso, g_session.hitchGpuHeavy, g_session.hitchCpuOrWait);
        LogInfo("Visual Anomalies: WhiteFlashes=%u (peakLuma=%d | w/ShadowSkip=%u w/PSO=%u w/FsrResize=%u) | ShadowSkip=%llu/%llu GeomAOSkip=%llu CubemapSkip=%llu FsrResizes=%u",
            g_session.whiteFlashesDetected, g_session.peakFlashLuma,
            g_session.flashesWithShadowSkip, g_session.flashesWithPso, g_session.flashesWithFsrResize,
            (unsigned long long)GetRE8ShadowCastSkipCount(), (unsigned long long)GetRE8ShadowLayerSkipCount(),
            (unsigned long long)GetRE8GaoSkipCount(),
            (unsigned long long)GetRE8CubemapSkipCount(), GetRE8FsrResizeCount());
        LogInfo("=================================================");
    }
    CloseLogFile();
    if (g_timerInit) timeEndPeriod(1);
    // Note: Do NOT wait on GPU fences or call COM Release during DLL_PROCESS_DETACH;
    // Windows DX12 driver threads may already be terminated during ExitProcess.
}
