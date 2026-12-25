#pragma once
#include <cstdint>

// Initialize RE8 native inline hooks (must be called after re8.exe is mapped).
void InitRE8EngineHooks();

// Apply active ModConfig settings safely to via::render::Renderer, RenderConfig, and ShadowManager.
// Call from Present/Render thread once per frame.
void UpdateRE8EnginePerFrame(float currentDrsScale, bool forceApply);

// Dump detailed RE8 Renderer, RenderConfig, ShadowManager, and RenderLayer tree to uhd630_mod.log.
void DumpRE8EngineDiagnostics();

// Set the active dynamic resolution scale used by hk_getFSRScale and Renderer->mImageQualityRate.
void SetRE8ActiveScale(float scale);
float GetRE8ActiveScale();

// Diagnostic counters for correlating visual anomalies / white flashes / hitches
uint64_t GetRE8ShadowCastSkipCount();
uint64_t GetRE8ShadowLayerSkipCount();
uint64_t GetRE8CubemapSkipCount();
uint64_t GetRE8GaoSkipCount();
uint32_t GetRE8FsrResizeCount();

// Live visibility-isolation diagnostic mode (cycled via F11; 0 = Normal)
void SetRE8VisDiagMode(int mode);
int  GetRE8VisDiagMode();
const char* GetRE8VisDiagName(int mode);

// Arm/disarm 1-frame zero-overhead culling telemetry capture (synced to deep profiler)
void SetRE8CullDiagCapture(bool enable);

// Feed smooth GPU load pressure [0.0 .. 1.0] (25ms -> 32ms) for adaptive culling/LOD/FXAA
void SetRE8GpuPressure(float pressure);
float GetRE8GpuPressure();
