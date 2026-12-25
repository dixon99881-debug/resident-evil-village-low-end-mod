#include "config.h"
#include "hooks_util.h"
#include "re8_engine.h"
#include "dx12_hook.h"

#include <windows.h>
#include <unknwn.h>
#include <mutex>
#include <cstring>
#include <cctype>

namespace {

HMODULE g_realDInput8 = nullptr;
std::once_flag g_loadOnce;
bool g_isTargetRE8 = false;

using FnDirectInput8Create  = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
using FnDllCanUnloadNow     = HRESULT(WINAPI*)();
using FnDllGetClassObject   = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
using FnDllRegisterServer   = HRESULT(WINAPI*)();
using FnDllUnregisterServer = HRESULT(WINAPI*)();
using FnGetdfDIJoystick     = void*(WINAPI*)();

FnDirectInput8Create  pDirectInput8Create  = nullptr;
FnDllCanUnloadNow     pDllCanUnloadNow     = nullptr;
FnDllGetClassObject   pDllGetClassObject   = nullptr;
FnDllRegisterServer   pDllRegisterServer   = nullptr;
FnDllUnregisterServer pDllUnregisterServer = nullptr;
FnGetdfDIJoystick     pGetdfDIJoystick     = nullptr;

void EnsureRealDInput8() {
    std::call_once(g_loadOnce, []() {
        char sysDir[MAX_PATH] = {};
        GetSystemDirectoryA(sysDir, MAX_PATH);
        char dllPath[MAX_PATH] = {};
        snprintf(dllPath, sizeof(dllPath), "%s\\dinput8.dll", sysDir);
        g_realDInput8 = LoadLibraryA(dllPath);
        if (g_realDInput8) {
            pDirectInput8Create  = reinterpret_cast<FnDirectInput8Create>(GetProcAddress(g_realDInput8, "DirectInput8Create"));
            pDllCanUnloadNow     = reinterpret_cast<FnDllCanUnloadNow>(GetProcAddress(g_realDInput8, "DllCanUnloadNow"));
            pDllGetClassObject   = reinterpret_cast<FnDllGetClassObject>(GetProcAddress(g_realDInput8, "DllGetClassObject"));
            pDllRegisterServer   = reinterpret_cast<FnDllRegisterServer>(GetProcAddress(g_realDInput8, "DllRegisterServer"));
            pDllUnregisterServer = reinterpret_cast<FnDllUnregisterServer>(GetProcAddress(g_realDInput8, "DllUnregisterServer"));
            pGetdfDIJoystick     = reinterpret_cast<FnGetdfDIJoystick>(GetProcAddress(g_realDInput8, "GetdfDIJoystick"));
        }
    });
}

bool IsProcessRE8() {
    char buf[MAX_PATH] = {};
    if (!GetModuleFileNameA(nullptr, buf, MAX_PATH)) return false;
    const char* base = strrchr(buf, '\\');
    base = base ? (base + 1) : buf;
    const char* want = "re8.exe";
    while (*base && *want) {
        if (tolower((unsigned char)*base) != *want) return false;
        ++base; ++want;
    }
    return *base == '\0' && *want == '\0';
}

} // namespace

extern "C" {

HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE hinst, DWORD dwVersion, REFIID riidltf, LPVOID* ppvOut, LPUNKNOWN punkOuter) {
    EnsureRealDInput8();
    if (!pDirectInput8Create) return E_FAIL;
    return pDirectInput8Create(hinst, dwVersion, riidltf, ppvOut, punkOuter);
}

HRESULT WINAPI Proxy_DllCanUnloadNow() {
    EnsureRealDInput8();
    if (!pDllCanUnloadNow) return S_FALSE;
    return pDllCanUnloadNow();
}

HRESULT WINAPI Proxy_DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) {
    EnsureRealDInput8();
    if (!pDllGetClassObject) return CLASS_E_CLASSNOTAVAILABLE;
    return pDllGetClassObject(rclsid, riid, ppv);
}

HRESULT WINAPI Proxy_DllRegisterServer() {
    EnsureRealDInput8();
    if (!pDllRegisterServer) return E_FAIL;
    return pDllRegisterServer();
}

HRESULT WINAPI Proxy_DllUnregisterServer() {
    EnsureRealDInput8();
    if (!pDllUnregisterServer) return E_FAIL;
    return pDllUnregisterServer();
}

void* WINAPI Proxy_GetdfDIJoystick() {
    EnsureRealDInput8();
    if (!pGetdfDIJoystick) return nullptr;
    return pGetdfDIJoystick();
}

} // extern "C"

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID /*lpReserved*/) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        g_isTargetRE8 = IsProcessRE8();
        if (g_isTargetRE8) {
            InitPathsAndLogging();
            InstallCrashLogger();
            LoadConfigIni();
            InitRE8EngineHooks();
            InitDX12Hooks();
            LogInfo("UHD630 TurboMod initialized cleanly inside re8.exe!");
        }
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        if (g_isTargetRE8) {
            ShutdownDX12Hooks();
            LogInfo("UHD630 TurboMod detached cleanly.");
        }
    }
    return TRUE;
}
