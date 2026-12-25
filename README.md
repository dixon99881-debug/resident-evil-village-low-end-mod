# Resident Evil Village Low End Mod (RE8 FPS Boost — Intel UHD 630 TurboMod v2.0)

[![Release](https://img.shields.io/github/v/release/dixon99881-debug/resident-evil-village-low-end-mod?label=Download&color=brightgreen)](https://github.com/dixon99881-debug/resident-evil-village-low-end-mod/releases/latest)
[![Platform](https://img.shields.io/badge/Platform-Windows%20x64-blue)]()
[![API](https://img.shields.io/badge/API-DirectX%2012%20%7C%20RE%20Engine-orange)]()
[![Language](https://img.shields.io/badge/C%2B%2B-20%20(MSVC)-informational)]()
[![License](https://img.shields.io/github/license/dixon99881-debug/resident-evil-village-low-end-mod)](LICENSE)

An open-source **Resident Evil Village (RE8) low end PC mod & FPS boost** (`dinput8.dll` proxy) built in native C++20 for DirectX 12 and RE Engine. Designed from the ground up to make *Resident Evil Village* playable at a **stable 30 FPS** on **Intel UHD Graphics 630**, integrated graphics (iGPU), low-VRAM GPUs, and potato PCs — **without modifying any game `.pak` files**.

> **[Download Latest Release (`v2.0` — `dinput8.dll` + `uhd630_mod.ini`)](https://github.com/dixon99881-debug/resident-evil-village-low-end-mod/releases/latest)**

---

## Why This Mod Exists

Even on the lowest built-in graphics settings, *Resident Evil Village* runs heavy render passes (Volumetric Fog, Shadow Cascades, GeometryAO, duplicate Z-Prepass, high-anisotropy DDR4 texture bandwidth, and Async Compute stalls) that bottleneck integrated GPUs like **Intel UHD 630** below 15–20 FPS.

Instead of just lowering INI values, **RE8 Low End Mod (TurboMod v2.0)** hooks directly into the **RE Engine renderer** and **DirectX 12 pipeline** at runtime to strip unnecessary GPU overhead while keeping enemies, landmarks, and UI sharp and playable.

> **Supported Game Build:** `re8.exe` v1.1.0.3 (April 2023 Gold Edition — `214,705,792` bytes).  
> Every inline hook verifies function prologues before patching and skips safely on signature mismatch.

---

## Key Features & Optimizations

### 1. Native RE Engine Render Hooks (`src/re8_engine.cpp`)
- **Temporal Interlaced Rendering + Adaptive FidelityFX CAS:** Renders at half-width (`DeinterlaceType=2` TemporalBlend) and upscales cleanly to 720p with AMD FidelityFX CAS — automatically shedding CAS under heavy GPU load (`CopyImageWithDepth`, saving ~1.55 ms with zero screen flashes).
- **Heavy Render Pass Bypass:** Safely bypasses Volumetric Fog (`VolumetricFog::draw`/`update`), Dynamic Shadow Casters (`ShadowCast`, `DeferredLightSDSM -> DeferredLightFast`), full-screen GeometryAO (`ApplyGeometryAO`), Cloudscape/Aerial Perspective, real-time Cubemap Recapture spikes, and duplicate Z-Prepass draws.
- **Smart World-Size & Actor Culling (`SmartWorldCull`):** NDC-corrected tiered culling with GPU-load pressure adaptation — keeps skinned actors/enemies and large structures visible at distance while culling tiny distant clutter aggressively.
- **Geometry-Verified Safe Smart LOD:** Lowers distant mesh LOD safely within valid mesh tiers (`<= numLods - 2`) so trees, rocks, and characters never pop out or vanish.
- **Single-Engine iGPU Tuning:** Disables Async Compute cross-queue preemption stalls, cloth/hair swing physics, GPU particle lighting, and shrinks transparent/VFX buffer overhead.

### 2. DirectX 12 & Shared DDR4 Bandwidth Reduction (`src/dx12_hook.cpp`)
- **DX12 Sampler & MIP Optimization:** Intercepts `CreateSampler` to cap Anisotropic filtering / force Bilinear on world samplers and apply `WorldMipLodBias` to reduce DDR4 memory bandwidth & L3 cache misses on iGPUs while keeping HUD/UI text sharp.
- **Hybrid 30 FPS Frame Pacer:** Smooth 30 FPS limiter with VSync override to prevent double-buffered drops down to 20 FPS.
- **In-Game DX12 HUD Overlay & Deep GPU Pass Profiler:** Displays live FPS, 1% Low, frametime, active GPU/CPU ms, VRAM usage/budget, render scale, draw/dispatch counts, and automatically captures per-pass GPU timing breakdowns to `uhd630_mod.log` when FPS drops.
- **Zero-Stall Temperature Monitor (`src/temp_monitor.h`):** Lightweight background (~1 Hz) CPU/GPU temperature monitor supporting HWiNFO, MSI Afterburner, RTSS, AIDA64, Core Temp, LibreHardwareMonitor / OpenHardwareMonitor WMI, and native WDDM D3DKMT / Intel IGCL.

---

## Presets

| Preset | Name | Best For | Details |
| :---: | :--- | :--- | :--- |
| `0` | **Vanilla (Baseline)** | A/B Benchmarking | All optimizations OFF; HUD & GPU profiler active. |
| `1` | **UHD630 Sharp 30 (Recommended)** | General Gameplay (720p) | 51% Temporal Interlaced (`652x367[Int] -> 1280x720`) + Adaptive FidelityFX CAS, FXAA, Z-Prepass OFF, Shadows/VolFog/AO/PostFX OFF, SmartWorldCull + Safe Smart LOD. |
| `2` | **UHD630 Progressive 30** | No Interlacing | 55% Progressive (`704x396 -> 1280x720`) + CAS, FXAA, same pass optimizations without interlacing. |
| `3` | **UHD630 Heavy Combat** | Dense Outdoor / Boss Fights | 52% Temporal Interlaced, tighter culling, FoliageV2 OFF, Atmosphere OFF for maximum GPU headroom. |

Set `UseCustomOverrides=1` inside `uhd630_mod.ini` to customize individual settings manually.

---

## Quick Installation (No Build Required)

1. Go to the **[Latest Release](https://github.com/dixon99881-debug/resident-evil-village-low-end-mod/releases/latest)** and download `RE8-UHD630Mod-v2.0.zip` (or both `dinput8.dll` and `uhd630_mod.ini`).
2. Extract/copy **`dinput8.dll`** and **`uhd630_mod.ini`** directly into your *Resident Evil Village* installation folder (the same folder as `re8.exe`).
3. Launch the game and set your display resolution to **1280×720** for optimal Intel UHD 630 performance.
4. *(Optional)* Edit `uhd630_mod.ini` anytime and press **`F7`** in-game to live-reload without restarting.

### Uninstall
Delete `dinput8.dll`, `uhd630_mod.ini`, and `uhd630_mod.log` from the game folder. No game files are ever altered.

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

## FAQ & Troubleshooting

**Q: Does this Resident Evil Village low end mod work on Intel HD / UHD / Iris Xe / AMD Vega iGPUs?**  
A: Yes! Although tuned specifically around **Intel UHD Graphics 630** (dual-channel DDR4), the DX12 sampler optimizations, frame pacer, and RE Engine render pass bypasses benefit any low-end or integrated DirectX 12 GPU.

**Q: Does it permanently modify my game files?**  
A: No. It runs purely as a `dinput8.dll` proxy loaded at launch. Removing `dinput8.dll` restores the game 100% to vanilla.

**Q: The image looks too soft / I want sharper visuals (or more FPS).**  
A: Press **`Page Up` / `Page Down`** in-game to adjust internal render scale by ±5% live, press **`F2`** to switch between *Sharp 30*, *Progressive 30*, and *Heavy Combat*, or set `UseCustomOverrides=1` in `uhd630_mod.ini` and press **`F7`** to reload.

**Q: How do I hide the FPS overlay?**  
A: Press **`F1`** in-game to switch between `FULL`, `COMPACT`, and `OFF` (or set `HudMode=2` in `uhd630_mod.ini`).

---

## Building from Source

### Requirements
- Windows 10 / 11 (x64)
- Visual Studio with **Desktop development with C++** (MSVC x64, C++20) and Windows SDK

### Build Steps
1. Open [`build.bat`](build.bat) and verify that the `vcvars64.bat` path matches your Visual Studio installation.
2. Run:
   ```bat
   build.bat
   ```
3. The compiled binary is written to `build\dinput8.dll` (and automatically copied to `..\dinput8.dll` when the repo lives inside the game folder).

---

## Project Structure

```text
.
├── build.bat                 # MSVC x64 C++20 build script
├── uhd630_mod.ini            # Default mod configuration
├── LICENSE                   # MIT License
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

---

## License

Released under the [MIT License](LICENSE).
