# Resident Evil Village — Intel UHD 630 Low-End Mod (TurboMod v2.0)

Native C++20 DirectX 12 & RE Engine optimization mod (`dinput8.dll` proxy) built specifically to achieve a smooth, playable **30 FPS** on **Intel UHD Graphics 630** and other low-end integrated GPUs in *Resident Evil Village*.

> **Target Binary:** `re8.exe` v1.1.0.3 (April 2023 Gold Edition — `214,705,792` bytes).  
> Inline hooks verify function prologues before patching and skip safely if a signature mismatches.

---

## Key Features

### RE Engine Native Optimizations (`src/re8_engine.cpp`)
- **Resolution & Reconstruction Control:** Temporal Interlaced Rendering (`DeinterlaceType=2`) paired with Adaptive AMD FidelityFX CAS Scaling (automatically falls back to `CopyImageWithDepth` under heavy GPU load to save ~1.55 ms without frame flashes).
- **Heavy Render Pass Bypass:** Native hooks for Volumetric Fog (`VolumetricFog::draw`/`update`), Dynamic Shadows (`ShadowCast`, `DeferredLightSDSM -> DeferredLightFast` bypass), GeometryAO (`ApplyGeometryAO` + controller), Atmosphere/Cloudscape, Cubemap Recapture spikes, and duplicate Z-Prepass skipping.
- **Smart World-Size & Actor Culling (`SmartWorldCull`):** NDC-corrected tiered culling with GPU-load pressure adaptation — preserves skinned actors/enemies and large landmarks at distance while aggressively trimming small distant clutter.
- **Geometry-Verified Safe Smart LOD:** Lowers mesh LOD safely within valid LOD tiers (`<= numLods - 2`) to avoid missing/vanishing meshes.
- **Single-Engine iGPU Tuning:** Disables Async Compute preemption stalls, cloth/hair swing physics, particle lighting, and reduces transparent/VFX buffer & effect volume overhead.

### DirectX 12 & Bandwidth Optimizations (`src/dx12_hook.cpp`)
- **Shared DDR4 Bandwidth Reduction:** Intercepts DX12 sampler creation to cap Anisotropic filtering / force Bilinear on world samplers and apply `WorldMipLodBias` while keeping UI/HUD sharp.
- **Hybrid 30 FPS Frame Pacer:** Smooth 30 FPS limiter with VSync override support to avoid double-buffered 20 FPS drops.
- **In-Game DX12 HUD Overlay & Deep GPU Profiler:** Real-time FPS, 1% low, frametime, active GPU/CPU ms, VRAM budget, resolution scale, draw/dispatch counts, and automatic 1-frame per-pass GPU breakdown logging to `uhd630_mod.log` on FPS drops.
- **Lightweight Temperature Monitor (`src/temp_monitor.h`):** Off-render-thread (~1 Hz) CPU/GPU temperature telemetry supporting HWiNFO, MSI Afterburner, RTSS, AIDA64, Core Temp, LibreHardwareMonitor/OpenHardwareMonitor WMI, and native D3DKMT / Intel IGCL APIs.

---

## Presets

| Preset | Name | Description |
| :---: | :--- | :--- |
| `0` | **Vanilla (Baseline)** | All optimizations OFF; HUD and profiler remain active for A/B benchmarking. |
| `1` | **UHD630 Sharp 30 (Recommended)** | 51% Temporal Interlaced (`652x367[Int] -> 1280x720`) + Adaptive FidelityFX CAS, FXAA, Z-Prepass OFF, Shadows/VolFog/AO/PostFX OFF, SmartWorldCull + Safe Smart LOD. |
| `2` | **UHD630 Progressive 30** | Non-interlaced option (`55%` progressive `704x396 -> 1280x720` + CAS) for A/B testing without interlacing. |
| `3` | **UHD630 Heavy Combat** | Extra headroom for dense outdoor Village / boss fights (`52%` Temporal Interlaced, tighter culling, FoliageV2 OFF, Atmosphere OFF). |

Set `UseCustomOverrides=1` in `uhd630_mod.ini` to override individual parameters instead of using preset defaults.

---

## In-Game Hotkeys

| Key | Action |
| :--- | :--- |
| `F1` | Cycle HUD Mode (`FULL` / `COMPACT` / `OFF`) |
| `F2` | Cycle Preset (`0` Vanilla → `1` Sharp 30 → `2` Progressive 30 → `3` Heavy Combat) |
| `F3` | Toggle Dynamic Resolution Scaling (DRS) |
| `F4` | Cycle Volumetric Fog (`OFF` / `ULTRALOW` / `VANILLA`) |
| `F5` | Cycle Shadows (`OFF` / `CACHED128` / `DYN128` / `VANILLA`) |
| `F6` | Toggle Temporal Interlaced Rendering |
| `F7` | Live-reload `uhd630_mod.ini` |
| `F8` | Capture manual deep GPU pass profile snapshot to `uhd630_mod.log` |
| `F9` | Toggle 30 FPS Frame Cap (`LOCKED` / `UNCAPPED`) |
| `F10` | Cycle Anti-Aliasing (`FXAA` / `TAA` / `FXAA+TAA` / `OFF`) |
| `]` | Cycle Visibility-Isolation Diagnostic Mode (`VisDiag` 0–5) |
| `Page Up` / `Page Down` | Adjust manual render scale `±5%` (pauses DRS) |

---

## Installation (Prebuilt Release)

1. Download `dinput8.dll` and `uhd630_mod.ini` (or `RE8-UHD630Mod-v2.0.zip`) from the [Releases](../../releases) page.
2. Extract/copy both files into your *Resident Evil Village* game folder (next to `re8.exe`).
3. Launch the game at **1280x720** for optimal Intel UHD 630 performance.
4. Edit `uhd630_mod.ini` anytime and press `F7` in-game to live-reload settings.

To uninstall, simply delete `dinput8.dll`, `uhd630_mod.ini`, and `uhd630_mod.log` from the game directory.

---

## Building from Source

### Requirements
- Windows 10/11 x64
- Visual Studio with **Desktop development with C++** (MSVC x64 toolset, C++20) and Windows SDK

### Steps
1. Open `build.bat` and verify the `vcvars64.bat` path matches your installed Visual Studio version.
2. Run `build.bat`:
   ```bat
   build.bat
   ```
3. The compiled DLL will be output to `build\dinput8.dll` (and automatically copied to `..\dinput8.dll` if placed inside the game directory).

---

## Project Structure

```text
.
├── build.bat                 # MSVC x64 C++20 build script
├── uhd630_mod.ini            # Default mod configuration
└── src/
    ├── config.h / .cpp       # Preset definitions, INI loader, logging
    ├── dinput8.def           # DLL export forwarding table
    ├── dinput8_proxy.cpp     # DirectInput8 proxy entry & DllMain
    ├── dx12_hook.h / .cpp    # DX12/DXGI hooks, HUD, hotkeys, pacer, GPU profiler
    ├── font8x8.h             # Embedded 8x8 bitmap font for HUD rendering
    ├── hooks_util.h / .cpp   # IAT, VTable, x64 inline hook + trampoline, crash logger
    ├── re8_engine.h / .cpp   # RE Engine native RVAs, render pass hooks, SmartCull & SafeLOD
    └── temp_monitor.h        # Multi-backend background CPU/GPU temperature monitor
```
