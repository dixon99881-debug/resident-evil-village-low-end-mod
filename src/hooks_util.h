#pragma once
#include <windows.h>
#include <cstdint>
#include <cstddef>

// Patch IAT entry in targetModule for importDllName!funcName -> newFunc.
// Returns original function pointer or nullptr if not found.
void* HookIAT(HMODULE targetModule, const char* importDllName, const char* funcName, void* newFunc);

// Patch VTable slot at vtable[index] -> newFunc. Returns original function pointer.
void* HookVTable(void* objectInstance, size_t index, void* newFunc);

// Verify expected bytes at addr, then install 14-byte absolute x64 JMP hook.
// If trampolineOut != nullptr, builds an executable trampoline copying copyLen bytes (>= 14, must be
// pure position-independent instructions with NO RIP-relative operands) + 14-byte JMP back to addr + copyLen.
bool InstallInlineHook(
    void* targetAddr,
    const uint8_t* expectedPrologue,
    size_t verifyLen,
    size_t copyLen,
    void* detourFunc,
    void** trampolineOut,
    const char* name
);

// Install unhandled exception logger for crash diagnostics.
void InstallCrashLogger();
