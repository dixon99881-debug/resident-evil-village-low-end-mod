#pragma once

#include <windows.h>
#include <wbemidl.h>
#include <oleauto.h>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <string_view>
#include <vector>
#include <algorithm>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "wbemuuid.lib")

// =========================================================================
// Lightweight background CPU/GPU temperature monitor for the in-game HUD.
// Polls off the render thread (~1 Hz) so Present() has zero stall/overhead.
//
// Tailored for Windows + Intel Core i5-8400 / Intel UHD Graphics 630:
//   1. HWiNFO Shared Memory         (Global\HWiNFO_SENS_SM2 / Local\...)
//   2. MSI Afterburner Shared Mem   (MAHMSharedMemory)
//   3. RTSS LHMDataProvider ShMem   (LHMDPSharedMemory)
//   4. AIDA64 Shared Memory         (AIDA64_SensorValues)
//   5. Core Temp Shared Memory      (CoreTempMappingObjectEx / CoreTempMappingObject)
//   6. LibreHardwareMonitor / OpenHardwareMonitor WMI
//   7. Native GPU APIs              (WDDM D3DKMT + Intel IGCL ControlLib)
//
// For Intel integrated GPUs (UHD 630 on i5-8400) sharing the CPU silicon die:
//   If an explicit GPU/GT sensor is present, that independent value is used.
//   Otherwise, when CPU package/core temperature is available on an Intel iGPU,
//   GPU temperature reflects the shared package die temperature (gpuSharedDie=true).
// =========================================================================

struct TempSnapshot {
    float cpuC = 0.0f;
    float gpuC = 0.0f;
    bool  cpuValid = false;
    bool  gpuValid = false;
    bool  gpuSharedDie = false;
    const char* source = "";
};

class TempMonitor {
public:
    void SetAdapter(LUID luid, uint32_t vendorId, bool isIntegrated) {
        adapterLuidLow_.store(luid.LowPart, std::memory_order_relaxed);
        adapterLuidHigh_.store(luid.HighPart, std::memory_order_relaxed);
        adapterVendorId_.store(vendorId, std::memory_order_relaxed);
        adapterIsIntegrated_.store(isIntegrated, std::memory_order_relaxed);
        adapterSet_.store(true, std::memory_order_release);
    }

    void SetHudVisible(bool visible) {
        hudVisible_.store(visible, std::memory_order_relaxed);
    }

    void Start() {
        bool expected = false;
        if (!running_.compare_exchange_strong(expected, true)) return;
        stopEvent_ = CreateEventA(nullptr, TRUE, FALSE, nullptr);
        thread_ = CreateThread(nullptr, 0, &TempMonitor::ThreadEntry, this, 0, nullptr);
        if (thread_) {
            SetThreadPriority(thread_, THREAD_PRIORITY_LOWEST);
        } else {
            running_.store(false, std::memory_order_release);
            if (stopEvent_) { CloseHandle(stopEvent_); stopEvent_ = nullptr; }
        }
    }

    // Non-blocking stop safe to call from DllMain(DLL_PROCESS_DETACH).
    void SignalStopNoWait() {
        running_.store(false, std::memory_order_release);
        if (stopEvent_) SetEvent(stopEvent_);
    }

    void Stop() {
        if (!running_.exchange(false)) return;
        if (stopEvent_) SetEvent(stopEvent_);
        if (thread_) {
            WaitForSingleObject(thread_, 2000);
            CloseHandle(thread_);
            thread_ = nullptr;
        }
        if (stopEvent_) {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
    }

    TempSnapshot GetSnapshot() const {
        TempSnapshot s;
        s.cpuC = cpuTempC_.load(std::memory_order_relaxed);
        s.gpuC = gpuTempC_.load(std::memory_order_relaxed);
        s.cpuValid = cpuValid_.load(std::memory_order_relaxed);
        s.gpuValid = gpuValid_.load(std::memory_order_relaxed);
        s.gpuSharedDie = gpuSharedDie_.load(std::memory_order_relaxed);
        s.source = sourceTag_.load(std::memory_order_relaxed);
        return s;
    }

    // Exposed for unit testing / direct single poll.
    void PollOnce() {
        float cpu = 0.0f, gpu = 0.0f;
        bool hasCpu = false, hasGpu = false;
        const char* src = "";

        // 1) HWiNFO Shared Memory
        if (ReadHWiNFO(cpu, hasCpu, gpu, hasGpu)) {
            src = "HWiNFO";
        }
        // 2) MSI Afterburner Shared Memory
        if ((!hasCpu || !hasGpu) && ReadAfterburner(cpu, hasCpu, gpu, hasGpu)) {
            if (!src[0]) src = "Afterburner";
        }
        // 3) RTSS LHMDataProvider Shared Memory
        if ((!hasCpu || !hasGpu) && ReadLhmSharedMem(cpu, hasCpu, gpu, hasGpu)) {
            if (!src[0]) src = "LHM";
        }
        // 4) AIDA64 Shared Memory
        if ((!hasCpu || !hasGpu) && ReadAida64(cpu, hasCpu, gpu, hasGpu)) {
            if (!src[0]) src = "AIDA64";
        }
        // 5) Core Temp Shared Memory (CPU)
        if (!hasCpu && ReadCoreTemp(cpu, hasCpu)) {
            if (!src[0]) src = "CoreTemp";
        }
        // 6) LibreHardwareMonitor / OpenHardwareMonitor WMI (+ HP BIOS WMI if elevated)
        if ((!hasCpu || !hasGpu) && ReadHardwareMonitorWmi(cpu, hasCpu, gpu, hasGpu)) {
            if (!src[0]) src = wmiSourceName_;
        }
        if ((!hasCpu || !hasGpu) && ReadHpBiosWmi(cpu, hasCpu, gpu, hasGpu)) {
            if (!src[0]) src = "HP-BIOS";
        }
        // 7) Native GPU APIs (D3DKMT / Intel IGCL) if GPU temp is still missing
        if (!hasGpu) {
            float nativeGpu = 0.0f;
            if (ReadD3dkmtGpuTemp(nativeGpu)) {
                gpu = nativeGpu;
                hasGpu = true;
                if (!src[0]) src = "WDDM";
            } else if (ReadIntelIgclGpuTemp(nativeGpu)) {
                gpu = nativeGpu;
                hasGpu = true;
                if (!src[0]) src = "IGCL";
            }
        }

        // Intel iGPU shared-die fallback (e.g., i5-8400 + UHD 630 on the same silicon die):
        // If CPU package/core temp is valid and no independent GT diode is exposed,
        // reflect the on-die package temperature for UHD 630.
        bool sharedDie = false;
        if (!hasGpu && hasCpu && IsIntelIntegratedGpu()) {
            gpu = cpu;
            hasGpu = true;
            sharedDie = true;
        }

        cpuTempC_.store(hasCpu ? cpu : 0.0f, std::memory_order_relaxed);
        gpuTempC_.store(hasGpu ? gpu : 0.0f, std::memory_order_relaxed);
        cpuValid_.store(hasCpu, std::memory_order_relaxed);
        gpuValid_.store(hasGpu, std::memory_order_relaxed);
        gpuSharedDie_.store(sharedDie, std::memory_order_relaxed);
        sourceTag_.store((hasCpu || hasGpu) ? src : "", std::memory_order_relaxed);
    }

private:
    static bool IsValidTempC(double t) {
        return std::isfinite(t) && t >= 5.0 && t <= 125.0;
    }

    static bool ContainsNoCase(const char* haystack, const char* needle) {
        if (!haystack || !needle || !*needle) return false;
        size_t nlen = strlen(needle);
        for (const char* p = haystack; *p; ++p) {
            size_t i = 0;
            while (i < nlen && p[i] &&
                   tolower(static_cast<unsigned char>(p[i])) == tolower(static_cast<unsigned char>(needle[i]))) {
                ++i;
            }
            if (i == nlen) return true;
        }
        return false;
    }

    static std::string SafeStr(const char* buf, size_t maxLen) {
        size_t n = 0;
        while (n < maxLen && buf[n] != '\0') ++n;
        return std::string(buf, n);
    }

    bool IsIntelIntegratedGpu() const {
        if (!adapterSet_.load(std::memory_order_acquire)) return true; // default target is UHD 630
        return adapterVendorId_.load(std::memory_order_relaxed) == 0x8086 &&
               adapterIsIntegrated_.load(std::memory_order_relaxed);
    }

    // ---------------------------------------------------------------------
    // 1. HWiNFO Shared Memory (Global\HWiNFO_SENS_SM2 / Local\HWiNFO_SENS_SM2)
    // ---------------------------------------------------------------------
#pragma pack(push, 1)
    struct HwinfoHeader {
        DWORD    dwSignature;
        DWORD    dwVersion;
        DWORD    dwRevision;
        int64_t  poll_time;
        DWORD    dwOffsetOfSensorSection;
        DWORD    dwSizeOfSensorElement;
        DWORD    dwNumSensorElements;
        DWORD    dwOffsetOfReadingSection;
        DWORD    dwSizeOfReadingElement;
        DWORD    dwNumReadingElements;
    };
    struct HwinfoSensor {
        DWORD dwSensorID;
        DWORD dwSensorInst;
        char  szSensorNameOrig[128];
        char  szSensorNameUser[128];
    };
    struct HwinfoReading {
        uint32_t tReading; // 1 = SENSOR_TYPE_TEMP
        DWORD    dwSensorIndex;
        DWORD    dwReadingID;
        char     szLabelOrig[128];
        char     szLabelUser[128];
        char     szUnit[16];
        double   Value;
        double   ValueMin;
        double   ValueMax;
        double   ValueAvg;
    };
#pragma pack(pop)

    bool ReadHWiNFO(float& outCpu, bool& hasCpu, float& outGpu, bool& hasGpu) {
        HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, "Global\\HWiNFO_SENS_SM2");
        if (!hMap) hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, "Local\\HWiNFO_SENS_SM2");
        if (!hMap) return false;

        HANDLE hMutex = OpenMutexA(SYNCHRONIZE, FALSE, "Global\\HWiNFO_SM2_MUTEX");
        bool locked = false;
        if (hMutex) {
            locked = (WaitForSingleObject(hMutex, 15) == WAIT_OBJECT_0);
        }

        const uint8_t* base = static_cast<const uint8_t*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0));
        bool gotAny = false;
        if (base) {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (VirtualQuery(base, &mbi, sizeof(mbi)) && mbi.RegionSize >= sizeof(HwinfoHeader)) {
                const size_t mapSize = mbi.RegionSize;
                const auto* hdr = reinterpret_cast<const HwinfoHeader*>(base);
                bool sigOk = (memcmp(&hdr->dwSignature, "HWiS", 4) == 0 || hdr->dwSignature == 0x48576953u) &&
                             (hdr->dwSignature != 0x44414544u);
                int64_t nowSec = static_cast<int64_t>(_time64(nullptr));
                bool fresh = (hdr->poll_time <= 0) || (std::llabs(nowSec - hdr->poll_time) <= 60);

                if (sigOk && fresh &&
                    hdr->dwSizeOfSensorElement >= sizeof(HwinfoSensor) &&
                    hdr->dwSizeOfReadingElement >= sizeof(HwinfoReading) &&
                    hdr->dwNumSensorElements < 2048 &&
                    hdr->dwNumReadingElements < 16384) {

                    const uint64_t sEnd = (uint64_t)hdr->dwOffsetOfSensorSection +
                                          (uint64_t)hdr->dwSizeOfSensorElement * hdr->dwNumSensorElements;
                    const uint64_t rEnd = (uint64_t)hdr->dwOffsetOfReadingSection +
                                          (uint64_t)hdr->dwSizeOfReadingElement * hdr->dwNumReadingElements;

                    if (sEnd <= mapSize && rEnd <= mapSize) {
                        int bestCpuPrio = -1;
                        float bestCpu = 0.0f;
                        float maxCore = 0.0f;
                        bool hasMaxCore = false;

                        int bestGpuPrio = -1;
                        float bestGpu = 0.0f;

                        for (DWORD i = 0; i < hdr->dwNumReadingElements; ++i) {
                            const auto* r = reinterpret_cast<const HwinfoReading*>(
                                base + hdr->dwOffsetOfReadingSection + (size_t)i * hdr->dwSizeOfReadingElement);
                            if (r->tReading != 1) continue; // SENSOR_TYPE_TEMP
                            if (!IsValidTempC(r->Value)) continue;

                            std::string label = SafeStr(r->szLabelOrig, sizeof(r->szLabelOrig));
                            std::string sensorName;
                            if (r->dwSensorIndex < hdr->dwNumSensorElements) {
                                const auto* s = reinterpret_cast<const HwinfoSensor*>(
                                    base + hdr->dwOffsetOfSensorSection + (size_t)r->dwSensorIndex * hdr->dwSizeOfSensorElement);
                                sensorName = SafeStr(s->szSensorNameOrig, sizeof(s->szSensorNameOrig));
                            }

                            const char* lbl = label.c_str();
                            const char* sn  = sensorName.c_str();

                            bool isCpuSensor = ContainsNoCase(sn, "CPU") || ContainsNoCase(sn, "Intel Core") ||
                                               ContainsNoCase(sn, "AMD Ryzen") || ContainsNoCase(sn, "DTS");
                            bool isGpuSensor = ContainsNoCase(sn, "GPU") || ContainsNoCase(sn, "UHD") ||
                                               ContainsNoCase(sn, "HD Graphics") || ContainsNoCase(sn, "Arc") ||
                                               ContainsNoCase(sn, "GeForce") || ContainsNoCase(sn, "Radeon");

                            // Reject distance-to-TjMAX readings
                            if (ContainsNoCase(lbl, "Distance")) continue;

                            // GPU temperature matching
                            if (!hasGpu) {
                                int prio = -1;
                                if (ContainsNoCase(lbl, "GPU Temperature") || ContainsNoCase(lbl, "GPU Core")) prio = 5;
                                else if (ContainsNoCase(lbl, "GT Core") || ContainsNoCase(lbl, "GT Temperature") ||
                                         _stricmp(lbl, "GT") == 0 || ContainsNoCase(lbl, "iGPU")) prio = 4;
                                else if (isGpuSensor && ContainsNoCase(lbl, "Temp")) prio = 3;
                                else if (ContainsNoCase(lbl, "GPU") && !ContainsNoCase(lbl, "Hot Spot") &&
                                         !ContainsNoCase(lbl, "Memory") && !ContainsNoCase(lbl, "VRM")) prio = 2;

                                if (prio > bestGpuPrio) {
                                    bestGpuPrio = prio;
                                    bestGpu = static_cast<float>(r->Value);
                                }
                            }

                            // CPU temperature matching
                            if (!hasCpu) {
                                int prio = -1;
                                if (ContainsNoCase(lbl, "CPU Package")) prio = 6;
                                else if (ContainsNoCase(lbl, "Core Max")) prio = 5;
                                else if (ContainsNoCase(lbl, "Tctl/Tdie") || ContainsNoCase(lbl, "CPU Die")) prio = 5;
                                else if (ContainsNoCase(lbl, "Core Average")) prio = 4;
                                else if (isCpuSensor && ContainsNoCase(lbl, "Package")) prio = 4;
                                else if (isCpuSensor && ContainsNoCase(lbl, "Core #")) {
                                    float v = static_cast<float>(r->Value);
                                    if (!hasMaxCore || v > maxCore) { maxCore = v; hasMaxCore = true; }
                                } else if (_stricmp(lbl, "CPU") == 0 || ContainsNoCase(lbl, "CPU Temp")) {
                                    prio = 2;
                                }

                                if (prio > bestCpuPrio) {
                                    bestCpuPrio = prio;
                                    bestCpu = static_cast<float>(r->Value);
                                }
                            }
                        }

                        if (!hasCpu) {
                            if (bestCpuPrio >= 0) { outCpu = bestCpu; hasCpu = true; gotAny = true; }
                            else if (hasMaxCore)  { outCpu = maxCore; hasCpu = true; gotAny = true; }
                        }
                        if (!hasGpu && bestGpuPrio >= 0) {
                            outGpu = bestGpu;
                            hasGpu = true;
                            gotAny = true;
                        }
                    }
                }
            }
            UnmapViewOfFile(base);
        }

        if (hMutex) {
            if (locked) ReleaseMutex(hMutex);
            CloseHandle(hMutex);
        }
        CloseHandle(hMap);
        return gotAny;
    }

    // ---------------------------------------------------------------------
    // 2. MSI Afterburner Shared Memory (MAHMSharedMemory)
    // ---------------------------------------------------------------------
    struct MahmHeader {
        DWORD dwSignature;
        DWORD dwVersion;
        DWORD dwHeaderSize;
        DWORD dwNumEntries;
        DWORD dwEntrySize;
        int32_t time;
        DWORD dwNumGpuEntries;
        DWORD dwGpuEntrySize;
    };
    struct MahmEntry {
        char  szSrcName[MAX_PATH];
        char  szSrcUnits[MAX_PATH];
        char  szLocalizedSrcName[MAX_PATH];
        char  szLocalizedSrcUnits[MAX_PATH];
        char  szRecommendedFormat[MAX_PATH];
        float data;
        float minLimit;
        float maxLimit;
        DWORD dwFlags;
        DWORD dwGpu;
        DWORD dwSrcId;
    };

    bool ReadAfterburner(float& outCpu, bool& hasCpu, float& outGpu, bool& hasGpu) {
        HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, "MAHMSharedMemory");
        if (!hMap) return false;

        const uint8_t* base = static_cast<const uint8_t*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0));
        bool gotAny = false;
        if (base) {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (VirtualQuery(base, &mbi, sizeof(mbi)) && mbi.RegionSize >= sizeof(MahmHeader)) {
                const size_t mapSize = mbi.RegionSize;
                const auto* hdr = reinterpret_cast<const MahmHeader*>(base);
                bool sigOk = (hdr->dwSignature == 0x4D41484Du); // 'MAHM'
                int64_t nowSec = static_cast<int64_t>(_time64(nullptr));
                bool fresh = (hdr->time <= 0) || (std::llabs(nowSec - (int64_t)hdr->time) <= 60);

                if (sigOk && fresh && hdr->dwVersion >= 0x00020000u &&
                    hdr->dwHeaderSize >= sizeof(MahmHeader) &&
                    hdr->dwEntrySize >= sizeof(MahmEntry) &&
                    hdr->dwNumEntries < 4096) {

                    const uint64_t endOff = (uint64_t)hdr->dwHeaderSize + (uint64_t)hdr->dwEntrySize * hdr->dwNumEntries;
                    if (endOff <= mapSize) {
                        int bestCpuPrio = -1;
                        float bestCpu = 0.0f;
                        float maxCpuCore = 0.0f;
                        bool hasCpuCore = false;

                        int bestGpuPrio = -1;
                        float bestGpu = 0.0f;

                        for (DWORD i = 0; i < hdr->dwNumEntries; ++i) {
                            const auto* e = reinterpret_cast<const MahmEntry*>(
                                base + hdr->dwHeaderSize + (size_t)i * hdr->dwEntrySize);
                            if (!IsValidTempC(e->data)) continue;

                            std::string name = SafeStr(e->szSrcName, sizeof(e->szSrcName));
                            const char* nm = name.c_str();

                            if (!hasGpu && (e->dwSrcId == 0x00000000u || ContainsNoCase(nm, "GPU temperature") || ContainsNoCase(nm, "GPU1 temperature"))) {
                                int prio = (e->dwSrcId == 0x00000000u && e->dwGpu == 0) ? 4 : 3;
                                if (prio > bestGpuPrio) {
                                    bestGpuPrio = prio;
                                    bestGpu = e->data;
                                }
                            }
                            if (!hasCpu && (e->dwSrcId == 0x00000080u || (ContainsNoCase(nm, "CPU") && ContainsNoCase(nm, "temperature")))) {
                                if (_stricmp(nm, "CPU temperature") == 0) {
                                    bestCpuPrio = 5;
                                    bestCpu = e->data;
                                } else {
                                    if (!hasCpuCore || e->data > maxCpuCore) {
                                        maxCpuCore = e->data;
                                        hasCpuCore = true;
                                    }
                                }
                            }
                        }

                        if (!hasCpu) {
                            if (bestCpuPrio >= 0) { outCpu = bestCpu; hasCpu = true; gotAny = true; }
                            else if (hasCpuCore)  { outCpu = maxCpuCore; hasCpu = true; gotAny = true; }
                        }
                        if (!hasGpu && bestGpuPrio >= 0) {
                            outGpu = bestGpu;
                            hasGpu = true;
                            gotAny = true;
                        }
                    }
                }
            }
            UnmapViewOfFile(base);
        }
        CloseHandle(hMap);
        return gotAny;
    }

    // ---------------------------------------------------------------------
    // 3. RTSS LHMDataProvider XML Shared Memory (LHMDPSharedMemory)
    // ---------------------------------------------------------------------
    static bool ContainsNoCaseSV(std::string_view hay, const char* needle) {
        if (hay.empty() || !needle || !*needle) return false;
        size_t nlen = strlen(needle);
        if (nlen > hay.size()) return false;
        for (size_t i = 0; i + nlen <= hay.size(); ++i) {
            size_t j = 0;
            while (j < nlen &&
                   tolower(static_cast<unsigned char>(hay[i + j])) ==
                   tolower(static_cast<unsigned char>(needle[j]))) {
                ++j;
            }
            if (j == nlen) return true;
        }
        return false;
    }

    static bool EqualsNoCaseSV(std::string_view a, const char* b) {
        size_t blen = strlen(b);
        if (a.size() != blen) return false;
        for (size_t i = 0; i < blen; ++i) {
            if (tolower(static_cast<unsigned char>(a[i])) != tolower(static_cast<unsigned char>(b[i]))) return false;
        }
        return true;
    }

    static bool ExtractTagView(std::string_view block, std::string_view openTag, std::string_view closeTag, std::string_view& out) {
        size_t p0 = block.find(openTag);
        if (p0 == std::string_view::npos) return false;
        p0 += openTag.size();
        size_t p1 = block.find(closeTag, p0);
        if (p1 == std::string_view::npos) return false;
        out = block.substr(p0, p1 - p0);
        return true;
    }

    static double ParseTempSV(std::string_view sv) {
        char buf[32];
        size_t n = std::min<size_t>(sv.size(), sizeof(buf) - 1);
        for (size_t i = 0; i < n; ++i) buf[i] = (sv[i] == ',') ? '.' : sv[i];
        buf[n] = '\0';
        return strtod(buf, nullptr);
    }

    bool ReadLhmSharedMem(float& outCpu, bool& hasCpu, float& outGpu, bool& hasGpu) {
        HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, "LHMDPSharedMemory");
        if (!hMap) return false;

        HANDLE hMutex = OpenMutexA(SYNCHRONIZE, FALSE, "Global\\Access_LHMDPSharedMemory");
        bool locked = false;
        if (hMutex) {
            locked = (WaitForSingleObject(hMutex, 15) == WAIT_OBJECT_0);
        }

        const char* base = static_cast<const char*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0));
        bool gotAny = false;
        if (base) {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (VirtualQuery(base, &mbi, sizeof(mbi)) && mbi.RegionSize > 16) {
                size_t maxBytes = std::min<size_t>(mbi.RegionSize, 1024 * 1024);
                size_t len = strnlen(base, maxBytes);
                std::string_view xml(base, len);

                int bestCpuPrio = -1;
                float bestCpu = 0.0f;
                float maxCore = 0.0f;
                bool hasMaxCore = false;

                int bestGpuPrio = -1;
                float bestGpu = 0.0f;

                size_t pos = 0;
                while (true) {
                    size_t s0 = xml.find("<sensor>", pos);
                    if (s0 == std::string_view::npos) break;
                    size_t s1 = xml.find("</sensor>", s0);
                    if (s1 == std::string_view::npos) break;
                    std::string_view block = xml.substr(s0, s1 - s0 + 9);
                    pos = s1 + 9;

                    std::string_view type, id, name, valSv;
                    if (!ExtractTagView(block, "<type>", "</type>", type) || !EqualsNoCaseSV(type, "Temperature")) continue;
                    if (!ExtractTagView(block, "<value>", "</value>", valSv)) continue;
                    ExtractTagView(block, "<id>", "</id>", id);
                    ExtractTagView(block, "<name>", "</name>", name);

                    double val = ParseTempSV(valSv);
                    if (!IsValidTempC(val)) continue;
                    if (ContainsNoCaseSV(name, "Distance")) continue;

                    bool isCpu = ContainsNoCaseSV(id, "cpu");
                    bool isGpu = ContainsNoCaseSV(id, "gpu");

                    if (!hasCpu && isCpu) {
                        int prio = -1;
                        if (ContainsNoCaseSV(name, "CPU Package")) prio = 6;
                        else if (ContainsNoCaseSV(name, "Core Max")) prio = 5;
                        else if (ContainsNoCaseSV(name, "Core Average")) prio = 4;
                        else if (ContainsNoCaseSV(name, "Core #") || ContainsNoCaseSV(name, "CPU Core")) {
                            float fv = static_cast<float>(val);
                            if (!hasMaxCore || fv > maxCore) { maxCore = fv; hasMaxCore = true; }
                        } else if (ContainsNoCaseSV(name, "Package") || ContainsNoCaseSV(name, "Tctl")) {
                            prio = 4;
                        }
                        if (prio > bestCpuPrio) {
                            bestCpuPrio = prio;
                            bestCpu = static_cast<float>(val);
                        }
                    }

                    if (!hasGpu && (isGpu || ContainsNoCaseSV(name, "GPU") || ContainsNoCaseSV(name, "GT Core"))) {
                        int prio = -1;
                        if (ContainsNoCaseSV(name, "GPU Core")) prio = 5;
                        else if (ContainsNoCaseSV(name, "GPU") && !ContainsNoCaseSV(name, "Hot Spot") && !ContainsNoCaseSV(name, "Memory")) prio = 4;
                        else if (isGpu) prio = 3;
                        if (prio > bestGpuPrio) {
                            bestGpuPrio = prio;
                            bestGpu = static_cast<float>(val);
                        }
                    }
                }

                if (!hasCpu) {
                    if (bestCpuPrio >= 0) { outCpu = bestCpu; hasCpu = true; gotAny = true; }
                    else if (hasMaxCore)  { outCpu = maxCore; hasCpu = true; gotAny = true; }
                }
                if (!hasGpu && bestGpuPrio >= 0) {
                    outGpu = bestGpu;
                    hasGpu = true;
                    gotAny = true;
                }
            }
            UnmapViewOfFile(base);
        }
        if (hMutex) {
            if (locked) ReleaseMutex(hMutex);
            CloseHandle(hMutex);
        }
        CloseHandle(hMap);
        return gotAny;
    }

    // ---------------------------------------------------------------------
    // 4. AIDA64 Shared Memory (AIDA64_SensorValues)
    // ---------------------------------------------------------------------
    bool ReadAida64(float& outCpu, bool& hasCpu, float& outGpu, bool& hasGpu) {
        HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, "AIDA64_SensorValues");
        if (!hMap) return false;

        const char* base = static_cast<const char*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0));
        bool gotAny = false;
        if (base) {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (VirtualQuery(base, &mbi, sizeof(mbi)) && mbi.RegionSize > 16) {
                size_t maxBytes = std::min<size_t>(mbi.RegionSize, 512 * 1024);
                size_t len = strnlen(base, maxBytes);
                std::string_view xml(base, len);

                int bestCpuPrio = -1;
                float bestCpu = 0.0f;
                float maxCore = 0.0f;
                bool hasMaxCore = false;

                int bestGpuPrio = -1;
                float bestGpu = 0.0f;

                size_t pos = 0;
                while (true) {
                    size_t t0 = xml.find("<temp>", pos);
                    if (t0 == std::string_view::npos) break;
                    size_t t1 = xml.find("</temp>", t0);
                    if (t1 == std::string_view::npos) break;
                    std::string_view block = xml.substr(t0, t1 - t0 + 7);
                    pos = t1 + 7;

                    std::string_view id, valSv;
                    if (!ExtractTagView(block, "<value>", "</value>", valSv)) continue;
                    ExtractTagView(block, "<id>", "</id>", id);

                    double val = ParseTempSV(valSv);
                    if (!IsValidTempC(val)) continue;

                    if (!hasCpu) {
                        int prio = -1;
                        if (EqualsNoCaseSV(id, "TCPUPKG")) prio = 6;
                        else if (EqualsNoCaseSV(id, "TCPU")) prio = 5;
                        else if (ContainsNoCaseSV(id, "TCC-")) {
                            float fv = static_cast<float>(val);
                            if (!hasMaxCore || fv > maxCore) { maxCore = fv; hasMaxCore = true; }
                        }
                        if (prio > bestCpuPrio) { bestCpuPrio = prio; bestCpu = static_cast<float>(val); }
                    }
                    if (!hasGpu) {
                        int prio = -1;
                        if (EqualsNoCaseSV(id, "TGPU1DIO") || EqualsNoCaseSV(id, "TGPU1")) prio = 5;
                        else if (ContainsNoCaseSV(id, "TGPU") && !ContainsNoCaseSV(id, "HOT")) prio = 4;
                        if (prio > bestGpuPrio) { bestGpuPrio = prio; bestGpu = static_cast<float>(val); }
                    }
                }

                if (!hasCpu) {
                    if (bestCpuPrio >= 0) { outCpu = bestCpu; hasCpu = true; gotAny = true; }
                    else if (hasMaxCore)  { outCpu = maxCore; hasCpu = true; gotAny = true; }
                }
                if (!hasGpu && bestGpuPrio >= 0) { outGpu = bestGpu; hasGpu = true; gotAny = true; }
            }
            UnmapViewOfFile(base);
        }
        CloseHandle(hMap);
        return gotAny;
    }

    // ---------------------------------------------------------------------
    // 5. Core Temp Shared Memory (CoreTempMappingObjectEx / CoreTempMappingObject)
    // ---------------------------------------------------------------------
    struct CoreTempSharedData {
        unsigned int uiLoad[256];
        unsigned int uiTjMax[128];
        unsigned int uiCoreCnt;
        unsigned int uiCPUCnt;
        float        fTemp[256];
        float        fVID;
        float        fCPUSpeed;
        float        fFSBSpeed;
        float        fMultiplier;
        char         sCPUName[100];
        unsigned char ucFahrenheit;
        unsigned char ucDeltaToTjMax;
    };

    bool ReadCoreTemp(float& outCpu, bool& hasCpu) {
        HANDLE hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, "CoreTempMappingObjectEx");
        if (!hMap) hMap = OpenFileMappingA(FILE_MAP_READ, FALSE, "CoreTempMappingObject");
        if (!hMap) return false;

        const void* base = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
        bool gotAny = false;
        if (base) {
            MEMORY_BASIC_INFORMATION mbi = {};
            if (VirtualQuery(base, &mbi, sizeof(mbi)) && mbi.RegionSize >= sizeof(CoreTempSharedData)) {
                const auto* ct = reinterpret_cast<const CoreTempSharedData*>(base);
                unsigned int n = std::min<unsigned int>(ct->uiCoreCnt, 256u);
                float maxT = 0.0f;
                bool found = false;
                for (unsigned int i = 0; i < n; ++i) {
                    float t = ct->fTemp[i];
                    if (ct->ucDeltaToTjMax && ct->uiTjMax[0] > 0 && ct->uiTjMax[0] <= 130) {
                        t = static_cast<float>(ct->uiTjMax[0]) - t;
                    }
                    if (ct->ucFahrenheit) {
                        t = (t - 32.0f) * (5.0f / 9.0f);
                    }
                    if (IsValidTempC(t)) {
                        if (!found || t > maxT) { maxT = t; found = true; }
                    }
                }
                if (found) {
                    outCpu = maxT;
                    hasCpu = true;
                    gotAny = true;
                }
            }
            UnmapViewOfFile(base);
        }
        CloseHandle(hMap);
        return gotAny;
    }

    // ---------------------------------------------------------------------
    // 6. LibreHardwareMonitor / OpenHardwareMonitor WMI
    // ---------------------------------------------------------------------
    bool EnsureWmiConnected() {
        if (wmiServices_) return true;
        uint64_t now = GetTickCount64();
        if (now < wmiNextRetryMs_) return false;
        wmiNextRetryMs_ = now + 30000; // low-overhead 30s retry backoff when LHM/OHM WMI is absent

        if (!comInit_) {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE) {
                comInit_ = true;
                comOwned_ = SUCCEEDED(hr);
            } else {
                return false;
            }
        }

        if (!wmiLocator_) {
            HRESULT hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                          IID_IWbemLocator, reinterpret_cast<void**>(&wmiLocator_));
            if (FAILED(hr) || !wmiLocator_) return false;
        }

        const wchar_t* namespaces[2] = { L"ROOT\\LibreHardwareMonitor", L"ROOT\\OpenHardwareMonitor" };
        const char* names[2]         = { "LHM", "OHM" };
        for (int i = 0; i < 2; ++i) {
            BSTR ns = SysAllocString(namespaces[i]);
            if (!ns) continue;
            IWbemServices* svc = nullptr;
            HRESULT hr = wmiLocator_->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc);
            SysFreeString(ns);
            if (SUCCEEDED(hr) && svc) {
                CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                                  RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
                wmiServices_ = svc;
                wmiSourceName_ = names[i];
                return true;
            }
        }
        if (wmiLocator_) { wmiLocator_->Release(); wmiLocator_ = nullptr; }
        return false;
    }

    bool ReadHardwareMonitorWmi(float& outCpu, bool& hasCpu, float& outGpu, bool& hasGpu) {
        if (!EnsureWmiConnected()) return false;

        BSTR wql = SysAllocString(L"WQL");
        BSTR query = SysAllocString(L"SELECT Name, Parent, Value FROM Sensor WHERE SensorType='Temperature'");
        if (!wql || !query) {
            if (wql) SysFreeString(wql);
            if (query) SysFreeString(query);
            return false;
        }

        IEnumWbemClassObject* enumerator = nullptr;
        HRESULT hr = wmiServices_->ExecQuery(
            wql, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &enumerator);
        SysFreeString(wql);
        SysFreeString(query);

        if (FAILED(hr) || !enumerator) {
            wmiServices_->Release();
            wmiServices_ = nullptr;
            wmiNextRetryMs_ = GetTickCount64() + 5000;
            return false;
        }

        int bestCpuPrio = -1;
        float bestCpu = 0.0f;
        float maxCore = 0.0f;
        bool hasMaxCore = false;

        int bestGpuPrio = -1;
        float bestGpu = 0.0f;

        IWbemClassObject* obj = nullptr;
        ULONG returned = 0;
        while (enumerator->Next(500, 1, &obj, &returned) == S_OK && returned == 1) {
            VARIANT vName, vParent, vVal;
            VariantInit(&vName);
            VariantInit(&vParent);
            VariantInit(&vVal);

            obj->Get(L"Name", 0, &vName, nullptr, nullptr);
            obj->Get(L"Parent", 0, &vParent, nullptr, nullptr);
            obj->Get(L"Value", 0, &vVal, nullptr, nullptr);

            double val = 0.0;
            bool valOk = false;
            if (vVal.vt == VT_R4) { val = vVal.fltVal; valOk = true; }
            else if (vVal.vt == VT_R8) { val = vVal.dblVal; valOk = true; }
            else if (vVal.vt == VT_I4) { val = vVal.lVal; valOk = true; }
            else if (vVal.vt == VT_UI4) { val = vVal.ulVal; valOk = true; }
            else if (vVal.vt == VT_BSTR && vVal.bstrVal) {
                char numBuf[32] = {};
                WideCharToMultiByte(CP_ACP, 0, vVal.bstrVal, -1, numBuf, sizeof(numBuf) - 1, nullptr, nullptr);
                for (char* q = numBuf; *q; ++q) if (*q == ',') *q = '.';
                val = strtod(numBuf, nullptr);
                valOk = true;
            }

            if (valOk && IsValidTempC(val) && vName.vt == VT_BSTR && vName.bstrVal) {
                char nm[128] = {};
                char par[128] = {};
                WideCharToMultiByte(CP_ACP, 0, vName.bstrVal, -1, nm, sizeof(nm) - 1, nullptr, nullptr);
                if (vParent.vt == VT_BSTR && vParent.bstrVal) {
                    WideCharToMultiByte(CP_ACP, 0, vParent.bstrVal, -1, par, sizeof(par) - 1, nullptr, nullptr);
                }

                if (!ContainsNoCase(nm, "Distance")) {
                    bool isCpu = ContainsNoCase(par, "cpu");
                    bool isGpu = ContainsNoCase(par, "gpu");

                    if (!hasCpu && isCpu) {
                        int prio = -1;
                        if (ContainsNoCase(nm, "CPU Package")) prio = 6;
                        else if (ContainsNoCase(nm, "Core Max")) prio = 5;
                        else if (ContainsNoCase(nm, "Core Average")) prio = 4;
                        else if (ContainsNoCase(nm, "Core #") || ContainsNoCase(nm, "CPU Core")) {
                            float fv = static_cast<float>(val);
                            if (!hasMaxCore || fv > maxCore) { maxCore = fv; hasMaxCore = true; }
                        } else if (ContainsNoCase(nm, "Package")) {
                            prio = 4;
                        }
                        if (prio > bestCpuPrio) { bestCpuPrio = prio; bestCpu = static_cast<float>(val); }
                    }
                    if (!hasGpu && (isGpu || ContainsNoCase(nm, "GPU") || ContainsNoCase(nm, "GT Core"))) {
                        int prio = -1;
                        if (ContainsNoCase(nm, "GPU Core")) prio = 5;
                        else if (ContainsNoCase(nm, "GPU") && !ContainsNoCase(nm, "Hot Spot") && !ContainsNoCase(nm, "Memory")) prio = 4;
                        else if (isGpu) prio = 3;
                        if (prio > bestGpuPrio) { bestGpuPrio = prio; bestGpu = static_cast<float>(val); }
                    }
                }
            }

            VariantClear(&vName);
            VariantClear(&vParent);
            VariantClear(&vVal);
            obj->Release();
        }
        enumerator->Release();

        bool gotAny = false;
        if (!hasCpu) {
            if (bestCpuPrio >= 0) { outCpu = bestCpu; hasCpu = true; gotAny = true; }
            else if (hasMaxCore)  { outCpu = maxCore; hasCpu = true; gotAny = true; }
        }
        if (!hasGpu && bestGpuPrio >= 0) {
            outGpu = bestGpu;
            hasGpu = true;
            gotAny = true;
        }
        return gotAny;
    }

    // ---------------------------------------------------------------------
    // 6b. HP BIOS WMI (ROOT\HP\InstrumentedBIOS -> HP_BIOSSensor)
    //     Only attempted if process is already elevated (0 cost non-admin).
    // ---------------------------------------------------------------------
    bool IsProcessElevatedCached() {
        if (elevChecked_) return isElevated_;
        elevChecked_ = true;
        HANDLE tok = nullptr;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
            TOKEN_ELEVATION te = {};
            DWORD sz = sizeof(te);
            if (GetTokenInformation(tok, TokenElevation, &te, sizeof(te), &sz)) {
                isElevated_ = (te.TokenIsElevated != 0);
            }
            CloseHandle(tok);
        }
        return isElevated_;
    }

    bool ReadHpBiosWmi(float& outCpu, bool& hasCpu, float& outGpu, bool& hasGpu) {
        if (!IsProcessElevatedCached()) return false;
        if (hpBiosDisabled_) return false;

        if (!hpBiosSvc_) {
            uint64_t now = GetTickCount64();
            if (now < hpBiosNextRetryMs_) return false;
            hpBiosNextRetryMs_ = now + 60000;

            if (!comInit_) {
                HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE) {
                    comInit_ = true;
                    comOwned_ = SUCCEEDED(hr);
                } else {
                    hpBiosDisabled_ = true;
                    return false;
                }
            }
            IWbemLocator* loc = nullptr;
            if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_IWbemLocator, reinterpret_cast<void**>(&loc))) || !loc) {
                return false;
            }
            BSTR ns = SysAllocString(L"ROOT\\HP\\InstrumentedBIOS");
            IWbemServices* svc = nullptr;
            HRESULT hr = ns ? loc->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &svc) : E_OUTOFMEMORY;
            if (ns) SysFreeString(ns);
            loc->Release();
            if (FAILED(hr) || !svc) {
                hpBiosDisabled_ = true;
                return false;
            }
            CoSetProxyBlanket(svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                              RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
            hpBiosSvc_ = svc;
        }

        BSTR wql = SysAllocString(L"WQL");
        BSTR query = SysAllocString(L"SELECT Name, CurrentReading, SensorType FROM HP_BIOSSensor");
        if (!wql || !query) {
            if (wql) SysFreeString(wql);
            if (query) SysFreeString(query);
            return false;
        }

        IEnumWbemClassObject* enumerator = nullptr;
        HRESULT hr = hpBiosSvc_->ExecQuery(
            wql, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &enumerator);
        SysFreeString(wql);
        SysFreeString(query);

        if (FAILED(hr) || !enumerator) {
            hpBiosSvc_->Release();
            hpBiosSvc_ = nullptr;
            hpBiosDisabled_ = true;
            return false;
        }

        int bestCpuPrio = -1;
        float bestCpu = 0.0f;
        int bestGpuPrio = -1;
        float bestGpu = 0.0f;

        IWbemClassObject* obj = nullptr;
        ULONG returned = 0;
        while (enumerator->Next(500, 1, &obj, &returned) == S_OK && returned == 1) {
            VARIANT vName, vRead, vType;
            VariantInit(&vName);
            VariantInit(&vRead);
            VariantInit(&vType);
            obj->Get(L"Name", 0, &vName, nullptr, nullptr);
            obj->Get(L"CurrentReading", 0, &vRead, nullptr, nullptr);
            obj->Get(L"SensorType", 0, &vType, nullptr, nullptr);

            long sType = 0;
            if (vType.vt == VT_I4) sType = vType.lVal;
            else if (vType.vt == VT_UI4) sType = static_cast<long>(vType.ulVal);
            else if (vType.vt == VT_I2) sType = vType.iVal;

            double val = 0.0;
            bool valOk = false;
            if (vRead.vt == VT_I4) { val = vRead.lVal; valOk = true; }
            else if (vRead.vt == VT_UI4) { val = vRead.ulVal; valOk = true; }
            else if (vRead.vt == VT_R4) { val = vRead.fltVal; valOk = true; }
            else if (vRead.vt == VT_R8) { val = vRead.dblVal; valOk = true; }

            if (valOk && IsValidTempC(val) && vName.vt == VT_BSTR && vName.bstrVal) {
                char nm[128] = {};
                WideCharToMultiByte(CP_ACP, 0, vName.bstrVal, -1, nm, sizeof(nm) - 1, nullptr, nullptr);
                bool isTempType = (sType == 2) || ContainsNoCase(nm, "Temp") || ContainsNoCase(nm, "Thermal");
                if (isTempType) {
                    if (!hasCpu) {
                        int prio = -1;
                        if (ContainsNoCase(nm, "CPU") || ContainsNoCase(nm, "Processor")) prio = 5;
                        else if (ContainsNoCase(nm, "System") || ContainsNoCase(nm, "Thermal")) prio = 2;
                        if (prio > bestCpuPrio) { bestCpuPrio = prio; bestCpu = static_cast<float>(val); }
                    }
                    if (!hasGpu && (ContainsNoCase(nm, "GPU") || ContainsNoCase(nm, "Graphics"))) {
                        if (4 > bestGpuPrio) { bestGpuPrio = 4; bestGpu = static_cast<float>(val); }
                    }
                }
            }

            VariantClear(&vName);
            VariantClear(&vRead);
            VariantClear(&vType);
            obj->Release();
        }
        enumerator->Release();

        bool gotAny = false;
        if (!hasCpu && bestCpuPrio >= 0) { outCpu = bestCpu; hasCpu = true; gotAny = true; }
        if (!hasGpu && bestGpuPrio >= 0) { outGpu = bestGpu; hasGpu = true; gotAny = true; }
        if (!gotAny) {
            hpBiosSvc_->Release();
            hpBiosSvc_ = nullptr;
            hpBiosDisabled_ = true;
        }
        return gotAny;
    }

    // ---------------------------------------------------------------------
    // 7a. WDDM D3DKMTQueryAdapterInfo (KMTQAITYPE_ADAPTERPERFDATA = 62)
    // ---------------------------------------------------------------------
    using D3DKMT_HANDLE_T = UINT;
    struct D3dkmtOpenLuid { LUID AdapterLuid; D3DKMT_HANDLE_T hAdapter; };
    struct D3dkmtClose { D3DKMT_HANDLE_T hAdapter; };
    struct D3dkmtQueryInfo { D3DKMT_HANDLE_T hAdapter; UINT Type; VOID* pPrivateDriverData; UINT PrivateDriverDataSize; };
    struct D3dkmtPerfData {
        UINT32 PhysicalAdapterIndex;
        UINT64 MemoryFrequency;
        UINT64 MaxMemoryFrequency;
        UINT64 MaxMemoryFrequencyOC;
        UINT64 MemoryBandwidth;
        UINT64 PCIEBandwidth;
        ULONG  FanRPM;
        ULONG  Power;
        ULONG  Temperature; // deci-Celsius (1 = 0.1 C)
        UCHAR  PowerStateOverride;
    };
    using FnOpenLuid = LONG(APIENTRY*)(D3dkmtOpenLuid*);
    using FnCloseAdp = LONG(APIENTRY*)(const D3dkmtClose*);
    using FnQueryAdp = LONG(APIENTRY*)(const D3dkmtQueryInfo*);

    bool ReadD3dkmtGpuTemp(float& outGpu) {
        if (!adapterSet_.load(std::memory_order_acquire)) return false;
        if (d3dkmtChecked_ && !d3dkmtSupported_) return false;

        HMODULE gdi = GetModuleHandleA("gdi32.dll");
        if (!gdi) { d3dkmtChecked_ = true; return false; }
        auto fnOpen  = reinterpret_cast<FnOpenLuid>(GetProcAddress(gdi, "D3DKMTOpenAdapterFromLuid"));
        auto fnClose = reinterpret_cast<FnCloseAdp>(GetProcAddress(gdi, "D3DKMTCloseAdapter"));
        auto fnQuery = reinterpret_cast<FnQueryAdp>(GetProcAddress(gdi, "D3DKMTQueryAdapterInfo"));
        if (!fnOpen || !fnClose || !fnQuery) { d3dkmtChecked_ = true; return false; }

        D3dkmtOpenLuid oa = {};
        oa.AdapterLuid.LowPart  = adapterLuidLow_.load(std::memory_order_relaxed);
        oa.AdapterLuid.HighPart = adapterLuidHigh_.load(std::memory_order_relaxed);
        if (fnOpen(&oa) != 0 || !oa.hAdapter) { d3dkmtChecked_ = true; return false; }

        D3dkmtPerfData pd = {};
        D3dkmtQueryInfo q = {};
        q.hAdapter = oa.hAdapter;
        q.Type = 62; // KMTQAITYPE_ADAPTERPERFDATA
        q.pPrivateDriverData = &pd;
        q.PrivateDriverDataSize = sizeof(pd);
        LONG st = fnQuery(&q);

        D3dkmtClose ca = { oa.hAdapter };
        fnClose(&ca);

        d3dkmtChecked_ = true;
        if (st == 0 && pd.Temperature > 50 && pd.Temperature < 1250) {
            d3dkmtSupported_ = true;
            outGpu = static_cast<float>(pd.Temperature) * 0.1f;
            return true;
        }
        return false;
    }

    // ---------------------------------------------------------------------
    // 7b. Intel IGCL (ControlLib.dll) - for newer Intel drivers/GPUs
    // ---------------------------------------------------------------------
    struct CtlAppUid { uint32_t d1; uint16_t d2; uint16_t d3; uint8_t d4[8]; };
    struct CtlInitArgs { uint32_t Size; uint8_t Version; uint32_t AppVersion; uint32_t flags; uint32_t SupportedVersion; CtlAppUid uid; };
    struct CtlTempProps { uint32_t Size; uint8_t Version; uint32_t type; double maxTemperature; };
    using FnCtlInit      = int32_t(__cdecl*)(CtlInitArgs*, void**);
    using FnCtlClose     = int32_t(__cdecl*)(void*);
    using FnCtlEnumDev   = int32_t(__cdecl*)(void*, uint32_t*, void**);
    using FnCtlEnumTemp  = int32_t(__cdecl*)(void*, uint32_t*, void**);
    using FnCtlTempProps = int32_t(__cdecl*)(void*, CtlTempProps*);
    using FnCtlTempState = int32_t(__cdecl*)(void*, double*);

    bool ReadIntelIgclGpuTemp(float& outGpu) {
        if (!igclInitAttempted_) {
            igclInitAttempted_ = true;
            igclMod_ = LoadLibraryA("ControlLib.dll");
            if (igclMod_) {
                auto fnInit = reinterpret_cast<FnCtlInit>(GetProcAddress(igclMod_, "ctlInit"));
                auto fnEnumDev = reinterpret_cast<FnCtlEnumDev>(GetProcAddress(igclMod_, "ctlEnumerateDevices"));
                auto fnEnumTemp = reinterpret_cast<FnCtlEnumTemp>(GetProcAddress(igclMod_, "ctlEnumTemperatureSensors"));
                auto fnProps = reinterpret_cast<FnCtlTempProps>(GetProcAddress(igclMod_, "ctlTemperatureGetProperties"));
                igclTempState_ = reinterpret_cast<FnCtlTempState>(GetProcAddress(igclMod_, "ctlTemperatureGetState"));
                igclClose_ = reinterpret_cast<FnCtlClose>(GetProcAddress(igclMod_, "ctlClose"));

                if (fnInit && fnEnumDev && fnEnumTemp && igclTempState_) {
                    CtlInitArgs args = {};
                    args.Size = sizeof(args);
                    args.Version = 0;
                    args.AppVersion = (1u << 16);
                    args.flags = 1; // CTL_INIT_FLAG_USE_LEVEL_ZERO
                    if (fnInit(&args, &igclApi_) == 0 && igclApi_) {
                        uint32_t dCnt = 0;
                        if (fnEnumDev(igclApi_, &dCnt, nullptr) == 0 && dCnt > 0) {
                            std::vector<void*> devs(dCnt);
                            if (fnEnumDev(igclApi_, &dCnt, devs.data()) == 0) {
                                for (uint32_t d = 0; d < dCnt && !igclTempSensor_; ++d) {
                                    uint32_t tCnt = 0;
                                    if (fnEnumTemp(devs[d], &tCnt, nullptr) == 0 && tCnt > 0) {
                                        std::vector<void*> ts(tCnt);
                                        if (fnEnumTemp(devs[d], &tCnt, ts.data()) == 0) {
                                            for (uint32_t t = 0; t < tCnt; ++t) {
                                                CtlTempProps p = {};
                                                p.Size = sizeof(p);
                                                if (fnProps && fnProps(ts[t], &p) == 0 && (p.type == 1 || p.type == 0)) {
                                                    igclTempSensor_ = ts[t];
                                                    if (p.type == 1) break; // prefer GPU over GLOBAL
                                                }
                                            }
                                            if (!igclTempSensor_) igclTempSensor_ = ts[0];
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                // If IGCL is unsupported (e.g., Intel UHD 630 Gen9.5), immediately release
                // ControlLib.dll so zero extra DLLs/RAM stay resident in re8.exe.
                if (!igclTempSensor_) {
                    if (igclApi_ && igclClose_) { igclClose_(igclApi_); igclApi_ = nullptr; }
                    igclTempState_ = nullptr;
                    igclClose_ = nullptr;
                    FreeLibrary(igclMod_);
                    igclMod_ = nullptr;
                }
            }
        }
        if (!igclTempSensor_ || !igclTempState_) return false;
        double val = 0.0;
        if (igclTempState_(igclTempSensor_, &val) == 0 && IsValidTempC(val)) {
            outGpu = static_cast<float>(val);
            return true;
        }
        return false;
    }

    void CleanupThreadResources() {
        if (igclApi_ && igclClose_) { igclClose_(igclApi_); igclApi_ = nullptr; }
        igclTempSensor_ = nullptr;
        if (igclMod_) { FreeLibrary(igclMod_); igclMod_ = nullptr; }
        if (hpBiosSvc_) { hpBiosSvc_->Release(); hpBiosSvc_ = nullptr; }
        if (wmiServices_) { wmiServices_->Release(); wmiServices_ = nullptr; }
        if (wmiLocator_) { wmiLocator_->Release(); wmiLocator_ = nullptr; }
        if (comOwned_) { CoUninitialize(); comOwned_ = false; }
        comInit_ = false;
    }

    static DWORD WINAPI ThreadEntry(LPVOID param) {
        auto* self = static_cast<TempMonitor*>(param);
        while (self->running_.load(std::memory_order_acquire)) {
            if (self->hudVisible_.load(std::memory_order_relaxed)) {
                self->PollOnce();
            }
            if (self->stopEvent_) {
                if (WaitForSingleObject(self->stopEvent_, 1500) == WAIT_OBJECT_0) break;
            } else {
                Sleep(1500);
            }
        }
        self->CleanupThreadResources();
        return 0;
    }

    std::atomic<bool>        running_{ false };
    std::atomic<bool>        hudVisible_{ true };
    HANDLE                   thread_    = nullptr;
    HANDLE                   stopEvent_ = nullptr;

    std::atomic<bool>        adapterSet_{ false };
    std::atomic<DWORD>       adapterLuidLow_{ 0 };
    std::atomic<LONG>        adapterLuidHigh_{ 0 };
    std::atomic<uint32_t>    adapterVendorId_{ 0 };
    std::atomic<bool>        adapterIsIntegrated_{ true };

    std::atomic<float>       cpuTempC_{ 0.0f };
    std::atomic<float>       gpuTempC_{ 0.0f };
    std::atomic<bool>        cpuValid_{ false };
    std::atomic<bool>        gpuValid_{ false };
    std::atomic<bool>        gpuSharedDie_{ false };
    std::atomic<const char*> sourceTag_{ "" };

    // Thread-owned state (only accessed from background thread)
    bool           comInit_           = false;
    bool           comOwned_          = false;
    IWbemLocator*  wmiLocator_        = nullptr;
    IWbemServices* wmiServices_       = nullptr;
    const char*    wmiSourceName_     = "LHM";
    uint64_t       wmiNextRetryMs_    = 0;

    bool           elevChecked_       = false;
    bool           isElevated_        = false;
    bool           hpBiosDisabled_    = false;
    IWbemServices* hpBiosSvc_         = nullptr;
    uint64_t       hpBiosNextRetryMs_ = 0;

    bool           d3dkmtChecked_     = false;
    bool           d3dkmtSupported_   = false;

    bool           igclInitAttempted_ = false;
    HMODULE        igclMod_           = nullptr;
    void*          igclApi_           = nullptr;
    void*          igclTempSensor_    = nullptr;
    FnCtlTempState igclTempState_     = nullptr;
    FnCtlClose     igclClose_         = nullptr;
};
