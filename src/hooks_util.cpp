#include "hooks_util.h"
#include "config.h"
#include <cstring>
#include <cctype>
#include <mutex>

static bool StrEqualsI(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        ++a; ++b;
    }
    return *a == *b;
}

void* HookIAT(HMODULE targetModule, const char* importDllName, const char* funcName, void* newFunc) {
    if (!targetModule) return nullptr;
    auto base = reinterpret_cast<uint8_t*>(targetModule);
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return nullptr;
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return nullptr;

    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return nullptr;

    auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; imp->Name != 0; ++imp) {
        const char* dllName = reinterpret_cast<const char*>(base + imp->Name);
        if (!StrEqualsI(dllName, importDllName)) continue;

        auto origThunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(
            base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto iatThunk = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + imp->FirstThunk);

        for (; origThunk->u1.AddressOfData != 0; ++origThunk, ++iatThunk) {
            if (IMAGE_SNAP_BY_ORDINAL64(origThunk->u1.Ordinal)) continue;
            auto ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + origThunk->u1.AddressOfData);
            if (strcmp(reinterpret_cast<const char*>(ibn->Name), funcName) != 0) continue;

            DWORD oldProt = 0;
            if (!VirtualProtect(&iatThunk->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProt)) {
                LogError("HookIAT VirtualProtect failed for %s!%s", importDllName, funcName);
                return nullptr;
            }
            void* orig = reinterpret_cast<void*>(iatThunk->u1.Function);
            iatThunk->u1.Function = reinterpret_cast<ULONGLONG>(newFunc);
            VirtualProtect(&iatThunk->u1.Function, sizeof(void*), oldProt, &oldProt);
            LogInfo("HookIAT OK: %s!%s (%p -> %p)", importDllName, funcName, orig, newFunc);
            return orig;
        }
    }
    LogWarn("HookIAT not found: %s!%s", importDllName, funcName);
    return nullptr;
}

void* HookVTable(void* objectInstance, size_t index, void* newFunc) {
    if (!objectInstance) return nullptr;
    void** vtable = *reinterpret_cast<void***>(objectInstance);
    if (!vtable) return nullptr;

    static std::mutex s_vtMutex;
    std::lock_guard<std::mutex> lock(s_vtMutex);

    if (vtable[index] == newFunc) return nullptr; // Already hooked!

    DWORD oldProt = 0;
    if (!VirtualProtect(&vtable[index], sizeof(void*), PAGE_READWRITE, &oldProt)) {
        LogError("HookVTable VirtualProtect failed at index %zu", index);
        return nullptr;
    }
    void* orig = vtable[index];
    vtable[index] = newFunc;
    VirtualProtect(&vtable[index], sizeof(void*), oldProt, &oldProt);
    return orig;
}

static uint8_t* g_trampPool = nullptr;
static size_t g_trampOffset = 0;
static constexpr size_t kTrampPoolSize = 4096;

static uint8_t* AllocTrampoline(size_t sz) {
    if (!g_trampPool) {
        g_trampPool = reinterpret_cast<uint8_t*>(
            VirtualAlloc(nullptr, kTrampPoolSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    }
    if (!g_trampPool || g_trampOffset + sz + 16 > kTrampPoolSize) return nullptr;
    uint8_t* p = g_trampPool + g_trampOffset;
    g_trampOffset = (g_trampOffset + sz + 15) & ~size_t(15);
    return p;
}

static void WriteAbsJmp64(uint8_t* dst, void* target) {
    // FF 25 00 00 00 00 <uint64_t target>  (14 bytes, clobbers zero registers!)
    dst[0] = 0xFF;
    dst[1] = 0x25;
    dst[2] = 0x00;
    dst[3] = 0x00;
    dst[4] = 0x00;
    dst[5] = 0x00;
    uint64_t addr = reinterpret_cast<uint64_t>(target);
    memcpy(dst + 6, &addr, 8);
}

bool InstallInlineHook(
    void* targetAddr,
    const uint8_t* expectedPrologue,
    size_t verifyLen,
    size_t copyLen,
    void* detourFunc,
    void** trampolineOut,
    const char* name
) {
    if (!targetAddr || !detourFunc) return false;
    auto* dst = reinterpret_cast<uint8_t*>(targetAddr);

    if (expectedPrologue && verifyLen > 0) {
        if (memcmp(dst, expectedPrologue, verifyLen) != 0) {
            LogWarn("InlineHook [%s] signature mismatch at %p! Got %02X %02X %02X %02X %02X %02X (skipping safely)",
                name, targetAddr, dst[0], dst[1], dst[2], dst[3], dst[4], dst[5]);
            return false;
        }
    }

    if (trampolineOut) {
        if (copyLen < 14) {
            LogError("InlineHook [%s] copyLen (%zu) < 14!", name, copyLen);
            return false;
        }
        uint8_t* tramp = AllocTrampoline(copyLen + 14);
        if (!tramp) {
            LogError("InlineHook [%s] failed to alloc trampoline!", name);
            return false;
        }
        memcpy(tramp, dst, copyLen);
        WriteAbsJmp64(tramp + copyLen, dst + copyLen);
        FlushInstructionCache(GetCurrentProcess(), tramp, copyLen + 14);
        *trampolineOut = tramp;
    }

    DWORD oldProt = 0;
    size_t patchLen = (copyLen >= 14) ? copyLen : 14;
    if (!VirtualProtect(dst, patchLen, PAGE_EXECUTE_READWRITE, &oldProt)) {
        LogError("InlineHook [%s] VirtualProtect failed at %p", name, targetAddr);
        return false;
    }
    WriteAbsJmp64(dst, detourFunc);
    for (size_t i = 14; i < patchLen; ++i) dst[i] = 0x90; // NOP pad cleanly
    VirtualProtect(dst, patchLen, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), dst, patchLen);

    LogInfo("InlineHook OK: [%s] @ %p -> %p (tramp=%p)", name, targetAddr, detourFunc,
        trampolineOut ? *trampolineOut : nullptr);
    return true;
}

static LPTOP_LEVEL_EXCEPTION_FILTER g_prevFilter = nullptr;

static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord && ep->ContextRecord) {
        DWORD code = ep->ExceptionRecord->ExceptionCode;
        void* addr = ep->ExceptionRecord->ExceptionAddress;
        HMODULE mod = nullptr;
        char modName[MAX_PATH] = "unknown";
        uintptr_t rva = 0;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCSTR>(addr), &mod) && mod) {
            GetModuleFileNameA(mod, modName, MAX_PATH);
            rva = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
        }
        LogError("UNHANDLED EXCEPTION 0x%08X at %p (RVA 0x%llX in %s) | RAX=%016llX RCX=%016llX RDX=%016llX RSP=%016llX",
            code, addr, (unsigned long long)rva, modName,
            (unsigned long long)ep->ContextRecord->Rax,
            (unsigned long long)ep->ContextRecord->Rcx,
            (unsigned long long)ep->ContextRecord->Rdx,
            (unsigned long long)ep->ContextRecord->Rsp);
    }
    return g_prevFilter ? g_prevFilter(ep) : EXCEPTION_CONTINUE_SEARCH;
}

void InstallCrashLogger() {
    g_prevFilter = SetUnhandledExceptionFilter(CrashFilter);
}
