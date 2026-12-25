#pragma once
#include <windows.h>

// Install IAT hooks on re8.exe to intercept DXGI and D3D12 creation before the engine initializes.
void InitDX12Hooks();

// Cleanup on process detach.
void ShutdownDX12Hooks();
