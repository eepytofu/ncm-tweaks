// Native tweaks for NetEase Cloud Music (BetterNCM native_plugin).
// Audio timing fixes:
// 1. Decoder seek-skip divides an already-in-seconds target timestamp by 1000 a second time.
// 2. Stream decode loop skips post-seek PTS base sync for cached/streamed sources.
// 3. DirectSound reset forgets to clear play/last-play cursors and races the render thread;
//    WASAPI reset leaves position_us stale and ignores IAudioClock::GetPosition.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <atomic>

namespace {

enum NcmProcessType : int32_t {
    ProcUndetected = 0x0,
    ProcMain       = 0x0001,
    ProcRenderer   = 0x10,
    ProcGpu        = 0x100,
    ProcUtility    = 0x1000,
};

enum NativeApiType : int32_t {
    ApiInt     = 0,
    ApiBoolean = 1,
    ApiDouble  = 2,
    ApiString  = 3,
    ApiV8Value = 4,
};

using NativeFunction = char* (__cdecl*)(void** args);
using AddNativeApiFn = int (__cdecl*)(const NativeApiType* args, int argsNum, const char* id, NativeFunction fn);

struct PluginAPI {
    AddNativeApiFn addNativeAPI;
    const char* betterncmVersion;
    NcmProcessType processType;
    const uint16_t (*ncmVersion)[3];
};

enum PatchBit : uint32_t {
    PatchReadFrameDiv   = 1u << 0,
    PatchDecodeLoopPts  = 1u << 1,
    PatchStreamSeek     = 1u << 2,
    PatchStreamCheck    = 1u << 3,
    PatchDsReset        = 1u << 4,
    PatchDsWaitPlay     = 1u << 5,
    PatchDsWrite        = 1u << 6,
    PatchWasapiReset    = 1u << 7,
    PatchWasapiGetPos   = 1u << 8,
    PatchBiReports      = 1u << 9,
    PatchSubmitHint     = 1u << 10,
    PatchBiUploads      = 1u << 11,
    PatchApmReport      = 1u << 12,
    PatchApmTrigger     = 1u << 13,
    PatchCooper360      = 1u << 14,
    PatchP2P            = 1u << 15,
    PatchWinOcclusion   = 1u << 16,
    PatchPerfMonitor    = 1u << 17,
    PatchApmInit        = 1u << 18,
    PatchWebDbOpen      = 1u << 19,
    PatchCssSourcemap   = 1u << 20,
    PatchCmdLine        = 1u << 21,
    PatchBiLogStorage   = 1u << 22,
    PatchNativeLogLevel = 1u << 23,
    PatchWasapiWrite    = 1u << 24,
};

constexpr uint32_t kStreamPatches = PatchReadFrameDiv | PatchDecodeLoopPts | PatchStreamSeek | PatchStreamCheck;
constexpr uint32_t kDirectSoundPatches = PatchDsReset | PatchDsWaitPlay | PatchDsWrite;
constexpr uint32_t kWasapiPatches = PatchWasapiReset | PatchWasapiGetPos | PatchWasapiWrite;
constexpr uint32_t kExpectedPatches = PatchWasapiWrite | (PatchWasapiWrite - 1);
std::atomic<uint32_t> g_audioPatchMask{0};

enum FeatureBit : LONG {
    FixLyricTiming   = 1 << 0,
    BlockTelemetry   = 1 << 1,
    BlockPromoPopups = 1 << 2,
    BlockPushToasts  = 1 << 3,
    BlockP2P         = 1 << 4,
    OptimizePerf     = 1 << 5,
    OptimizeStorage  = 1 << 6,
};

constexpr DWORD kFeatureMask = 0x7Fu;

struct SharedState {
    // Protected during first creation by kInitMutexName; zero-filled until seeded.
    volatile LONG initialized;
    volatile LONG disabledFeatures;
    volatile LONG mainReady;
    volatile LONG patchMask;
    volatile LONG seekCount;
    volatile LONG dsResetCount;
    volatile LONG staleDropCount;
    volatile LONG wasapiResetCount;
    volatile LONG wasapiPosCount;
    volatile LONG biBlockedCount;
    volatile LONG vipBlockedCount;
    volatile LONG biUploadBlockedCount;
    volatile LONG apmBlockedCount;
    volatile LONG pushBlockedCount;
    volatile LONG cooperBlockedCount;
    volatile LONG p2pBlockedCount;
    volatile LONG perfMonBlockedCount;
    volatile LONG apmInitBlockedCount;
    volatile LONG webDbWalCount;
    volatile LONG webDbRevertCount;
    volatile LONG cssStrippedCount;
    volatile LONG cmdLinePatched;
    volatile LONG biStorageBlockedCount;
    volatile LONG nativeLogMuted;
    volatile LONG unsupportedVersion;
    alignas(8) volatile LONG64 cssSavedBytes;
};

SharedState* g_shared = nullptr;
HANDLE g_mapHandle = nullptr;
CRITICAL_SECTION g_apiLock;
CRITICAL_SECTION g_patchLock;
CRITICAL_SECTION g_dsLock;
CRITICAL_SECTION g_wasapiLock;
bool g_dllPinned = false;
int64_t g_qpcFreq = 0;

struct CsLock {
    CRITICAL_SECTION& cs;
    explicit CsLock(CRITICAL_SECTION& c) : cs(c) { EnterCriticalSection(&cs); }
    ~CsLock() { LeaveCriticalSection(&cs); }
    CsLock(const CsLock&) = delete;
    CsLock& operator=(const CsLock&) = delete;
};

// Byte-patch state (applied/restored dynamically when fixLyricTiming toggles).
struct BytePatch {
    uint8_t* addr = nullptr;
    uint8_t orig[16] = {};
    uint8_t patched[16] = {};
    size_t len = 0;
    bool active = false;
};

BytePatch g_patchReadFrameDiv;
BytePatch g_patchDecodeLoopPts;
std::atomic<bool> g_bytePatchesActive{false};
std::atomic<bool> g_bytePatchesDirty{false};
uint32_t g_basePatchMask = 0;
bool g_installMaskReady = false;

// Seek / DirectSound synchronization across caller, decoder, and device threads.
std::atomic<uint64_t> g_seekSeq{0};
std::atomic<void*> g_seekStream{nullptr};
std::atomic<uint64_t> g_seekStartTick{0};
std::atomic<void*> g_dsRestartOwner{nullptr};
std::atomic<int> g_dsWasPlaying{0};

// WASAPI hardware clock tracking (updated only on the audio render thread in hookWasapiWrite).
struct WasapiClockState {
    void* self = nullptr;
    void* clk = nullptr;
    uint64_t freq = 0;
    uint64_t lastClockPos = 0;
    double accumUs = 0.0;
    double speed = 1.0;
    int64_t lastQpc = 0;
    bool resetPending = false;
};

WasapiClockState g_wasapi;

constexpr wchar_t kRegSubKey[] = L"Software\\NcmTweaks";
constexpr wchar_t kRegValueDisabled[] = L"disabledFeatures";
constexpr wchar_t kSharedMapName[] = L"Local\\NcmTweaks_State_v2";
constexpr wchar_t kInitMutexName[] = L"Local\\NcmTweaks_Init_v2";

LONG loadPersistedDisabled() {
    DWORD val = 0;
    DWORD sz = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegSubKey, kRegValueDisabled,
                     RRF_RT_REG_DWORD, nullptr, &val, &sz) == ERROR_SUCCESS) {
        return static_cast<LONG>(val & kFeatureMask);
    }
    return 0;
}

bool savePersistedDisabled(LONG disabled) {
    DWORD val = static_cast<DWORD>(disabled) & kFeatureMask;
    return RegSetKeyValueW(HKEY_CURRENT_USER, kRegSubKey, kRegValueDisabled,
                           REG_DWORD, &val, sizeof(val)) == ERROR_SUCCESS;
}

void resetSessionSharedState(SharedState* shared) {
    // Clear stale per-session flags and counters if a lingering child process kept the section alive.
    InterlockedExchange(&shared->disabledFeatures, loadPersistedDisabled());
    InterlockedExchange(&shared->mainReady, 0);
    InterlockedExchange(&shared->patchMask, 0);
    InterlockedExchange(&shared->seekCount, 0);
    InterlockedExchange(&shared->dsResetCount, 0);
    InterlockedExchange(&shared->staleDropCount, 0);
    InterlockedExchange(&shared->wasapiResetCount, 0);
    InterlockedExchange(&shared->wasapiPosCount, 0);
    InterlockedExchange(&shared->biBlockedCount, 0);
    InterlockedExchange(&shared->vipBlockedCount, 0);
    InterlockedExchange(&shared->biUploadBlockedCount, 0);
    InterlockedExchange(&shared->apmBlockedCount, 0);
    InterlockedExchange(&shared->pushBlockedCount, 0);
    InterlockedExchange(&shared->cooperBlockedCount, 0);
    InterlockedExchange(&shared->p2pBlockedCount, 0);
    InterlockedExchange(&shared->perfMonBlockedCount, 0);
    InterlockedExchange(&shared->apmInitBlockedCount, 0);
    InterlockedExchange(&shared->webDbWalCount, 0);
    InterlockedExchange(&shared->webDbRevertCount, 0);
    InterlockedExchange(&shared->cssStrippedCount, 0);
    InterlockedExchange64(&shared->cssSavedBytes, 0);
    InterlockedExchange(&shared->cmdLinePatched, 0);
    InterlockedExchange(&shared->biStorageBlockedCount, 0);
    InterlockedExchange(&shared->nativeLogMuted, 0);
    InterlockedExchange(&shared->unsupportedVersion, 0);
    InterlockedExchange(&shared->initialized, 1);
}

bool initSharedState(bool isMainProcess) {
    if (g_shared) return true;
    HANDLE initLock = CreateMutexW(nullptr, FALSE, kInitMutexName);
    if (!initLock) return false;
    DWORD wait = WaitForSingleObject(initLock, 2000);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        CloseHandle(initLock);
        return false;
    }

    g_mapHandle = CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SharedState),
        kSharedMapName);
    if (!g_mapHandle) {
        ReleaseMutex(initLock);
        CloseHandle(initLock);
        return false;
    }
    void* view = MapViewOfFile(g_mapHandle, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedState));
    if (!view) {
        CloseHandle(g_mapHandle);
        g_mapHandle = nullptr;
        ReleaseMutex(initLock);
        CloseHandle(initLock);
        return false;
    }
    auto* shared = static_cast<SharedState*>(view);
    // ProcMain always resets per-session state; ProcRenderer seeds once if it starts first.
    if (isMainProcess) {
        resetSessionSharedState(shared);
    } else if (InterlockedCompareExchange(&shared->initialized, 0, 0) == 0) {
        InterlockedExchange(&shared->disabledFeatures, loadPersistedDisabled());
        InterlockedExchange(&shared->initialized, 1);
    }
    g_shared = shared;
    ReleaseMutex(initLock);
    CloseHandle(initLock);
    return true;
}

LONG sharedValue(volatile LONG& field) {
    return InterlockedCompareExchange(&field, 0, 0);
}

LONG64 sharedValue64(volatile LONG64& field) {
    return InterlockedCompareExchange64(&field, 0, 0);
}

bool isFeatureEnabled(FeatureBit feature) {
    return g_shared && !(sharedValue(g_shared->disabledFeatures) & feature);
}

inline bool wantsLyricTiming(uint32_t devicePatches = 0) {
    const uint32_t required = kStreamPatches | devicePatches;
    return (g_audioPatchMask.load(std::memory_order_acquire) & required) == required &&
        isFeatureEnabled(FixLyricTiming);
}

inline bool isLyricTimingEnabled(uint32_t devicePatches = 0) {
    return wantsLyricTiming(devicePatches) && g_bytePatchesActive.load(std::memory_order_acquire);
}

size_t parsePattern(const char* pattern, int16_t* bytes, size_t maxLen) {
    size_t len = 0;
    const char* p = pattern;
    while (*p) {
        while (*p == ' ' || *p == '\t') ++p;
        if (!*p) break;
        if (len >= maxLen) return 0; // Fail instead of silently truncating.
        if (p[0] == '?' && p[1] == '?') {
            bytes[len++] = -1;
            p += 2;
        } else {
            auto hexVal = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int hi = hexVal(p[0]);
            int lo = hexVal(p[1]);
            if (hi < 0 || lo < 0) return 0;
            bytes[len++] = static_cast<int16_t>((hi << 4) | lo);
            p += 2;
        }
    }
    return len;
}

inline bool matchPatternAt(const uint8_t* ptr, const int16_t* bytes, size_t len) {
    for (size_t j = 0; j < len; ++j) {
        if (bytes[j] != -1 && ptr[j] != static_cast<uint8_t>(bytes[j])) return false;
    }
    return true;
}

inline bool isCommonX64Byte(uint8_t b) {
    switch (b) {
    case 0x00: case 0x08: case 0x10: case 0x18: case 0x20: case 0x24:
    case 0x48: case 0x4c: case 0x55: case 0x57: case 0x81: case 0x83:
    case 0x85: case 0x89: case 0x8b: case 0x8d: case 0xcc: case 0xe8:
    case 0xec: case 0xff:
        return true;
    default:
        return false;
    }
}

// Check the pinned RVA first (<1 us on matching builds), falling back to a rare-byte memchr scan.
// Returns unique match, or nullptr if 0 or >1 matches are found.
uint8_t* findPattern(const uint8_t* imgBase, const uint8_t* textBase, size_t textSize,
                     uint32_t expectedRva, const char* pattern) {
    int16_t bytes[160];
    size_t len = parsePattern(pattern, bytes, sizeof(bytes) / sizeof(bytes[0]));
    if (len == 0 || textSize < len) return nullptr;

    if (expectedRva != 0 && imgBase) {
        const uint8_t* cand = imgBase + expectedRva;
        if (cand >= textBase && cand + len <= textBase + textSize &&
            matchPatternAt(cand, bytes, len)) {
            return const_cast<uint8_t*>(cand);
        }
    }

    size_t anchorIdx = 0;
    bool haveAnchor = false;
    for (size_t i = 0; i < len; ++i) {
        if (bytes[i] == -1) continue;
        if (!haveAnchor) {
            anchorIdx = i;
            haveAnchor = true;
        }
        if (!isCommonX64Byte(static_cast<uint8_t>(bytes[i]))) {
            anchorIdx = i;
            break;
        }
    }
    if (!haveAnchor) return nullptr;

    const uint8_t anchorByte = static_cast<uint8_t>(bytes[anchorIdx]);
    const uint8_t* searchStart = textBase + anchorIdx;
    const uint8_t* searchEnd = textBase + textSize - len + anchorIdx + 1;
    uint8_t* found = nullptr;

    const uint8_t* cur = searchStart;
    while (cur < searchEnd) {
        const auto* hit = static_cast<const uint8_t*>(
            memchr(cur, anchorByte, static_cast<size_t>(searchEnd - cur)));
        if (!hit) break;
        const uint8_t* cand = hit - anchorIdx;
        if (matchPatternAt(cand, bytes, len)) {
            if (found) return nullptr; // Refuse ambiguous matches.
            found = const_cast<uint8_t*>(cand);
        }
        cur = hit + 1;
    }
    return found;
}

bool getModuleTextSection(HMODULE mod, const uint8_t*& outBase, size_t& outSize, size_t* outImageSize = nullptr) {
    auto* base = reinterpret_cast<const uint8_t*>(mod);
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return false;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
    if (outImageSize) *outImageSize = nt->OptionalHeader.SizeOfImage;
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
        if (memcmp(sec[i].Name, ".text", 5) == 0 && (sec[i].Name[5] == '\0')) {
            outBase = base + sec[i].VirtualAddress;
            outSize = sec[i].Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

uint8_t* findWinOcclusionSite(const uint8_t* imgBase, size_t imgSize,
                              const uint8_t* textBase, size_t textSize) {
    constexpr char kPattern[] =
        "48 8d 15 ?? ?? ?? ?? 48 8d 4d 48 e8 ?? ?? ?? ?? "
        "48 8d 55 48 48 8d 8d ?? ?? 00 00 e8 ?? ?? ?? ?? 90 "
        "48 8d 15 ?? ?? ?? ?? 48 8d 8d ?? ?? 00 00";
    constexpr char kTargetStr[] = ",CalculateNativeWinOcclusion";
    constexpr size_t kTargetLen = sizeof(kTargetStr) - 1;
    int16_t bytes[64];
    size_t len = parsePattern(kPattern, bytes, sizeof(bytes) / sizeof(bytes[0]));
    if (len == 0 || textSize < len || !imgBase || imgSize < kTargetLen) return nullptr;

    auto isTarget = [&](const uint8_t* cand) -> bool {
        if (!matchPatternAt(cand, bytes, len)) return false;
        int32_t disp = 0;
        memcpy(&disp, cand + 3, sizeof(disp));
        const intptr_t off = (cand + 7 - imgBase) + disp;
        if (off < 0 || static_cast<size_t>(off) > imgSize - kTargetLen) return false;
        return memcmp(imgBase + off, kTargetStr, kTargetLen) == 0;
    };

    // Fast path on 3.1.46 pinned RVA before scanning .text.
    const uint8_t* pinned = imgBase + 0xd94922;
    if (pinned >= textBase && pinned + len <= textBase + textSize && isTarget(pinned)) {
        return const_cast<uint8_t*>(pinned);
    }

    uint8_t* found = nullptr;
    const uint8_t* anchorEnd = textBase + textSize - len + 10;
    const uint8_t* cur = textBase + 9; // Byte 9 is 0x4d (less common than 0x48).
    while (cur < anchorEnd) {
        const auto* hit = static_cast<const uint8_t*>(
            memchr(cur, 0x4d, static_cast<size_t>(anchorEnd - cur)));
        if (!hit) break;
        const uint8_t* cand = hit - 9;
        if (isTarget(cand)) {
            if (found) return nullptr;
            found = const_cast<uint8_t*>(cand);
        }
        cur = hit + 1;
    }
    return found;
}

bool writeCode(void* dst, const void* src, size_t len) {
    DWORD oldProt = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    memcpy(dst, src, len);
    VirtualProtect(dst, len, oldProt, &oldProt);
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    return true;
}

// Pack all detour trampolines into one RX page (only writable during each install) instead of
// leaving 19 separate 4 KB pages permanently RWX.
uint8_t* g_trampPage = nullptr;
size_t g_trampUsed = 0;
bool g_trampReadOnly = false;
constexpr size_t kTrampPageSize = 4096;

// Install a 14-byte absolute x64 detour (FF 25 00 00 00 00 <addr64>).
// Caller guarantees `stolenLen >= 14` covers whole non-RIP-relative prologue instructions.
bool installDetour(uint8_t* target, void* hookFn, size_t stolenLen, void** outTrampoline) {
    if (!target || stolenLen < 14 || stolenLen > 32) return false;
    const size_t slotSize = (stolenLen + 14 + 15) & ~static_cast<size_t>(15);
    if (!g_trampPage) {
        g_trampPage = static_cast<uint8_t*>(
            VirtualAlloc(nullptr, kTrampPageSize, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!g_trampPage) return false;
        g_trampUsed = 0;
        g_trampReadOnly = false;
    }
    if (g_trampUsed + slotSize > kTrampPageSize) return false;

    uint8_t* tramp = g_trampPage + g_trampUsed;
    DWORD oldProt = 0;
    // Existing trampolines in the same page may already be executing on host threads, so keep execute
    // permission active while appending the next slot, then drop write permission immediately.
    if (g_trampReadOnly) {
        if (!VirtualProtect(g_trampPage, kTrampPageSize, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
        g_trampReadOnly = false;
    }

    memcpy(tramp, target, stolenLen);
    uint8_t jmpBack[14] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
    uint64_t resumeAddr = reinterpret_cast<uint64_t>(target + stolenLen);
    memcpy(jmpBack + 6, &resumeAddr, sizeof(resumeAddr));
    memcpy(tramp + stolenLen, jmpBack, sizeof(jmpBack));
    FlushInstructionCache(GetCurrentProcess(), tramp, stolenLen + 14);

    DWORD rxProt = 0;
    if (!VirtualProtect(g_trampPage, kTrampPageSize, PAGE_EXECUTE_READ, &rxProt)) return false;
    g_trampReadOnly = true;

    uint8_t jmpHook[32];
    memset(jmpHook, 0x90, stolenLen);
    jmpHook[0] = 0xFF;
    jmpHook[1] = 0x25;
    jmpHook[2] = 0x00;
    jmpHook[3] = 0x00;
    jmpHook[4] = 0x00;
    jmpHook[5] = 0x00;
    uint64_t hookAddr = reinterpret_cast<uint64_t>(hookFn);
    memcpy(jmpHook + 6, &hookAddr, sizeof(hookAddr));

    *outTrampoline = tramp;
    if (!writeCode(target, jmpHook, stolenLen)) {
        *outTrampoline = nullptr;
        return false;
    }
    g_trampUsed += slotSize;
    return true;
}

bool applyBytePatch(BytePatch& patch, bool want) {
    if (!patch.addr) return true;
    if (patch.active == want) return true;
    if (writeCode(patch.addr, want ? patch.patched : patch.orig, patch.len)) {
        patch.active = want;
        return true;
    }
    return false;
}

void syncBytePatches() {
    CsLock lock(g_patchLock);
    bool want = wantsLyricTiming();
    bool ok1 = applyBytePatch(g_patchReadFrameDiv, want);
    bool ok2 = (!want || ok1) && applyBytePatch(g_patchDecodeLoopPts, want);
    if (want && !ok2) {
        applyBytePatch(g_patchReadFrameDiv, false);
        applyBytePatch(g_patchDecodeLoopPts, false);
    }
    g_bytePatchesActive.store(want && ok1 && ok2, std::memory_order_release);
    g_bytePatchesDirty.store(!ok1 || !ok2, std::memory_order_release);
    uint32_t byteMask = 0;
    if ((g_audioPatchMask.load(std::memory_order_acquire) & kStreamPatches) == kStreamPatches &&
        ok1 && ok2) {
        byteMask = PatchReadFrameDiv | PatchDecodeLoopPts;
    }
    if (g_shared && g_installMaskReady) {
        InterlockedExchange(&g_shared->patchMask, static_cast<LONG>(g_basePatchMask | byteMask));
    }
}

// --- DirectSound COM helpers (standard IDirectSoundBuffer vtable layout) ---
inline HRESULT dsbGetStatus(void* dsb, DWORD* status) {
    auto** vt = *reinterpret_cast<void***>(dsb);
    using Fn = HRESULT(__stdcall*)(void*, DWORD*);
    return reinterpret_cast<Fn>(vt[9])(dsb, status); // +0x48
}

inline HRESULT dsbPlayLooping(void* dsb) {
    auto** vt = *reinterpret_cast<void***>(dsb);
    using Fn = HRESULT(__stdcall*)(void*, DWORD, DWORD, DWORD);
    return reinterpret_cast<Fn>(vt[12])(dsb, 0, 0, 1); // +0x60, DSBPLAY_LOOPING
}

inline HRESULT dsbSetCurrentPosition(void* dsb, DWORD pos) {
    auto** vt = *reinterpret_cast<void***>(dsb);
    using Fn = HRESULT(__stdcall*)(void*, DWORD);
    return reinterpret_cast<Fn>(vt[13])(dsb, pos); // +0x68
}

inline HRESULT dsbStop(void* dsb) {
    auto** vt = *reinterpret_cast<void***>(dsb);
    using Fn = HRESULT(__stdcall*)(void*);
    return reinterpret_cast<Fn>(vt[18])(dsb); // +0x90
}

// --- WASAPI IAudioClock COM helpers ---
inline HRESULT clockGetFrequency(void* clk, uint64_t* freq) {
    auto** vt = *reinterpret_cast<void***>(clk);
    using Fn = HRESULT(__stdcall*)(void*, uint64_t*);
    return reinterpret_cast<Fn>(vt[3])(clk, freq); // +0x18
}

inline HRESULT clockGetPosition(void* clk, uint64_t* pos, uint64_t* qpc) {
    auto** vt = *reinterpret_cast<void***>(clk);
    using Fn = HRESULT(__stdcall*)(void*, uint64_t*, uint64_t*);
    return reinterpret_cast<Fn>(vt[4])(clk, pos, qpc); // +0x20
}

inline void clearDsCursors(uint8_t* self) {
    *reinterpret_cast<uint64_t*>(self + 0x168) = 0; // position_us
    *reinterpret_cast<uint32_t*>(self + 0x17c) = 0; // write_cursor
    *reinterpret_cast<uint32_t*>(self + 0x180) = 0; // play_cursor
    *reinterpret_cast<uint32_t*>(self + 0x184) = 0; // write_cursor_snapshot
    *reinterpret_cast<uint32_t*>(self + 0x188) = 0; // last_play_cursor
    *reinterpret_cast<uint32_t*>(self + 0x18c) = 0; // last_write_cursor
    *reinterpret_cast<uint64_t*>(self + 0x198) = 0; // wrap_count
    *reinterpret_cast<uint64_t*>(self + 0x1a0) = 0;
    *reinterpret_cast<uint64_t*>(self + 0x1a8) = 0; // free_bytes
    *reinterpret_cast<uint64_t*>(self + 0x1b0) = 0; // write_total
    *reinterpret_cast<uint64_t*>(self + 0x1b8) = 0; // scaled_written
    *reinterpret_cast<uint64_t*>(self + 0x1c0) = 0; // total_played_bytes
}

// --- Hook trampolines & detours ---
using StreamSeekFn      = void (*)(void* self, double sec);
using StreamCheckSeekFn = void (*)(void* self, void* outFlag, void* outMs);
using DsResetFn         = int (*)(void* self);
using DsWaitPlayFn      = int (*)(void* self);
using DsWriteFn         = int (*)(void* self, const void* data, int size, double speed);
using WasapiResetFn     = int (*)(void* self);
using WasapiGetPosFn    = uint64_t (*)(void* self);
using WasapiWriteFn     = int (*)(void* self, const void* data, int size, double speed);

StreamSeekFn      g_origStreamSeek      = nullptr;
StreamCheckSeekFn g_origStreamCheckSeek = nullptr;
DsResetFn         g_origDsReset         = nullptr;
DsWaitPlayFn      g_origDsWaitPlay      = nullptr;
DsWriteFn         g_origDsWrite         = nullptr;
WasapiResetFn     g_origWasapiReset     = nullptr;
WasapiGetPosFn    g_origWasapiGetPos    = nullptr;
WasapiWriteFn     g_origWasapiWrite     = nullptr;

inline int wasapiGetState(void* self) {
    auto** vt = *reinterpret_cast<void***>(self);
    using GetStateFn = int (*)(void*);
    return reinterpret_cast<GetStateFn>(vt[0xb0 / sizeof(void*)])(self);
}

void hookStreamSeek(void* self, double sec) {
    // Byte-patch toggling runs on the decoder thread in hookStreamCheckSeek so caller threads
    // never rewrite AudioDecoder::ReadFrame while the decoder is executing it.
    if (!isLyricTimingEnabled()) {
        g_origStreamSeek(self, sec);
        return;
    }
    uint64_t mySeq = g_seekSeq.fetch_add(1, std::memory_order_acq_rel) + 1;
    g_seekStartTick.store(GetTickCount64(), std::memory_order_release);
    g_seekStream.store(self, std::memory_order_release);
    g_origStreamSeek(self, sec);
    // Only keep the gate armed if AudioStream::Seek actually scheduled a decoder seek.
    auto* bytes = static_cast<uint8_t*>(self);
    if (*reinterpret_cast<int32_t*>(bytes + 0x40) != 1 &&
        g_seekSeq.load(std::memory_order_acquire) == mySeq) {
        void* expected = self;
        g_seekStream.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
    }
    if (g_shared) InterlockedIncrement(&g_shared->seekCount);
}

void hookStreamCheckSeek(void* self, void* outFlag, void* outMs) {
    if (g_bytePatchesDirty.load(std::memory_order_acquire) ||
        wantsLyricTiming() != g_bytePatchesActive.load(std::memory_order_acquire)) {
        syncBytePatches();
    }
    uint64_t seqBefore = g_seekSeq.load(std::memory_order_acquire);
    auto* bytes = static_cast<uint8_t*>(self);
    bool hadSeek = (*reinterpret_cast<int32_t*>(bytes + 0x40) == 1);
    g_origStreamCheckSeek(self, outFlag, outMs);
    if (hadSeek) {
        // Don't let an older seek clear a newer rapid seek's drop gate.
        if (g_seekSeq.load(std::memory_order_acquire) == seqBefore) {
            void* expected = self;
            g_seekStream.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
        }
    } else {
        // If playback switched to a new AudioStream before the old stream's seek settled, clear the stale gate.
        void* activeStream = g_seekStream.load(std::memory_order_acquire);
        if (activeStream && activeStream != self) {
            g_seekStream.compare_exchange_strong(activeStream, nullptr, std::memory_order_acq_rel);
        }
    }
}

int hookDsReset(void* self) {
    if (!isLyricTimingEnabled(kDirectSoundPatches)) {
        CsLock lock(g_dsLock);
        void* owner = g_dsRestartOwner.load(std::memory_order_acquire);
        if (owner == self) {
            g_dsWasPlaying.store(0, std::memory_order_release);
            g_dsRestartOwner.store(nullptr, std::memory_order_release);
        }
        return g_origDsReset(self);
    }
    auto* bytes = static_cast<uint8_t*>(self);
    int ret = 0;
    {
        CsLock lock(g_dsLock);
        void* dsb = *reinterpret_cast<void**>(bytes + 0x148);
        bool wasPlaying = false;
        if (dsb) {
            DWORD status = 0;
            if (SUCCEEDED(dsbGetStatus(dsb, &status)) && (status & 1u)) {
                wasPlaying = true;
                dsbStop(dsb);
            }
        }
        ret = g_origDsReset(self);
        clearDsCursors(bytes);
        if (wasPlaying) {
            g_dsWasPlaying.store(1, std::memory_order_release);
            g_dsRestartOwner.store(self, std::memory_order_release);
        } else {
            g_dsWasPlaying.store(0, std::memory_order_release);
            g_dsRestartOwner.store(nullptr, std::memory_order_release);
        }
    }
    if (g_shared) InterlockedIncrement(&g_shared->dsResetCount);
    return ret;
}

int hookDsWaitPlay(void* self) {
    if (g_dsRestartOwner.load(std::memory_order_acquire) == self) {
        // Buffer is intentionally stopped and empty while waiting for the first post-seek write.
        return 0;
    }
    return g_origDsWaitPlay(self);
}

int hookDsWrite(void* self, const void* data, int size, double speed) {
    bool timingEnabled = isLyricTimingEnabled(kDirectSoundPatches);
    bool needsRestart = (g_dsRestartOwner.load(std::memory_order_acquire) == self);
    if (!timingEnabled && !needsRestart) {
        return g_origDsWrite(self, data, size, speed);
    }
    // Discard any stale pre-seek PCM buffer still held by the device thread during an active seek.
    if (timingEnabled && g_seekStream.load(std::memory_order_acquire) != nullptr) {
        uint64_t startTick = g_seekStartTick.load(std::memory_order_acquire);
        uint64_t nowTick = GetTickCount64();
        if (nowTick < startTick || (nowTick - startTick) < 1500) {
            if (g_shared) InterlockedIncrement(&g_shared->staleDropCount);
            return 0;
        }
        g_seekStream.store(nullptr, std::memory_order_release);
    }

    auto* bytes = static_cast<uint8_t*>(self);
    CsLock lock(g_dsLock);
    int ret = 0;
    if (g_dsRestartOwner.load(std::memory_order_acquire) == self) {
        void* dsb = *reinterpret_cast<void**>(bytes + 0x148);
        clearDsCursors(bytes);
        if (dsb) dsbSetCurrentPosition(dsb, 0);
        ret = g_origDsWrite(self, data, size, speed);
        // Re-read dsb after g_origDsWrite in case DSERR_BUFFERLOST recreated or released it.
        void* dsbAfter = *reinterpret_cast<void**>(bytes + 0x148);
        int devState = *reinterpret_cast<int32_t*>(bytes + 0xd8);
        if (ret == 0 && dsbAfter && g_dsWasPlaying.load(std::memory_order_acquire) &&
            devState != 2 && devState != 3) {
            dsbPlayLooping(dsbAfter);
        }
        g_dsWasPlaying.store(0, std::memory_order_release);
        g_dsRestartOwner.store(nullptr, std::memory_order_release);
    } else {
        ret = g_origDsWrite(self, data, size, speed);
    }
    return ret;
}

int hookWasapiReset(void* self) {
    int stBefore = self ? wasapiGetState(self) : 0;
    int ret = g_origWasapiReset(self);
    // Stock Wasapi::Reset only resets IAudioClient when playing (1) or paused (2).
    if (isLyricTimingEnabled(kWasapiPatches) && ret == 0 && (stBefore == 1 || stBefore == 2)) {
        auto* bytes = static_cast<uint8_t*>(self);
        *reinterpret_cast<uint64_t*>(bytes + 0x1b8) = 0; // position_us (missed by stock Reset)
        *reinterpret_cast<uint64_t*>(bytes + 0x1c0) = 0; // bytes_written
        {
            CsLock lock(g_wasapiLock);
            g_wasapi.self = self;
            g_wasapi.clk = nullptr;
            g_wasapi.freq = 0;
            g_wasapi.lastClockPos = 0;
            g_wasapi.accumUs = 0.0;
            g_wasapi.lastQpc = 0;
            g_wasapi.resetPending = true;
        }
        if (g_shared) InterlockedIncrement(&g_shared->wasapiResetCount);
    }
    return ret;
}

int hookWasapiWrite(void* self, const void* data, int size, double speed) {
    int ret = g_origWasapiWrite(self, data, size, speed);
    if (!self || ret != 0 || !isLyricTimingEnabled(kWasapiPatches)) {
        return ret;
    }
    // Sample IAudioClock strictly on the audio render thread where self+0x178 is owned and live,
    // and integrate hardware clock deltas by `speed` so non-1.0x playback stays in sync.
    auto* bytes = static_cast<uint8_t*>(self);
    void* clk = *reinterpret_cast<void**>(bytes + 0x178);
    if (!clk) return ret;

    uint64_t freq = 0;
    uint64_t pos = 0;
    if (FAILED(clockGetFrequency(clk, &freq)) || freq == 0 ||
        FAILED(clockGetPosition(clk, &pos, nullptr))) {
        return ret;
    }

    const double effectiveSpeed = (speed > 0.05 && speed <= 8.0) ? speed : 1.0;
    const double rawUs = (static_cast<double>(pos) * 1000000.0) / static_cast<double>(freq);
    LARGE_INTEGER qpcNow = {};
    QueryPerformanceCounter(&qpcNow);

    uint64_t posUs = 0;
    {
        CsLock lock(g_wasapiLock);
        if (g_wasapi.self != self || g_wasapi.resetPending) {
            g_wasapi.self = self;
            g_wasapi.clk = clk;
            g_wasapi.freq = freq;
            g_wasapi.lastClockPos = pos;
            g_wasapi.accumUs = rawUs * effectiveSpeed;
            g_wasapi.resetPending = false;
        } else if (g_wasapi.clk != clk || g_wasapi.freq != freq || pos < g_wasapi.lastClockPos) {
            // Re-anchor without jumping when an endpoint hot-switches (e.g. Bluetooth reconnect).
            g_wasapi.clk = clk;
            g_wasapi.freq = freq;
            g_wasapi.lastClockPos = pos;
        } else {
            uint64_t deltaPos = pos - g_wasapi.lastClockPos;
            g_wasapi.accumUs += (static_cast<double>(deltaPos) * 1000000.0 / static_cast<double>(freq)) * effectiveSpeed;
            g_wasapi.lastClockPos = pos;
        }
        g_wasapi.speed = effectiveSpeed;
        g_wasapi.lastQpc = qpcNow.QuadPart;
        posUs = static_cast<uint64_t>(g_wasapi.accumUs);
    }
    *reinterpret_cast<uint64_t*>(bytes + 0x1b8) = posUs;
    return ret;
}

uint64_t hookWasapiGetPos(void* self) {
    if (!self || !isLyricTimingEnabled(kWasapiPatches)) {
        return g_origWasapiGetPos(self);
    }
    int st = wasapiGetState(self);
    if (st == 3) return 0; // Stopped.

    // Never dereference IAudioClock* from caller threads; read the audio-thread snapshot instead.
    bool haveSnapshot = false;
    double outUs = 0.0;
    {
        CsLock lock(g_wasapiLock);
        if (g_wasapi.self == self) {
            haveSnapshot = true;
            if (!g_wasapi.resetPending) {
                outUs = g_wasapi.accumUs;
                if (st == 1 && g_wasapi.lastQpc > 0 && g_qpcFreq > 0) {
                    LARGE_INTEGER qpcNow = {};
                    QueryPerformanceCounter(&qpcNow);
                    int64_t dt = qpcNow.QuadPart - g_wasapi.lastQpc;
                    if (dt > 0) {
                        double extraUs = (static_cast<double>(dt) * 1000000.0) / static_cast<double>(g_qpcFreq);
                        if (extraUs > 200000.0) extraUs = 200000.0;
                        outUs += extraUs * g_wasapi.speed;
                    }
                }
            }
        }
    }
    if (haveSnapshot) {
        if (g_shared) InterlockedIncrement(&g_shared->wasapiPosCount);
        return static_cast<uint64_t>(outUs);
    }
    return g_origWasapiGetPos(self);
}

using LogMultiFn = void (*)(void* controller, const void* batch);
using SubmitHintFn = void (*)(void* manager, const void* hint);
using BiOnUploadFn = int (*)(void* self, const char* url, const char** files, int count, int* outFailed);
using ApmReportPerfFn = int (*)(void* inst, const char* data, int len);
using ApmTriggerFn = int (*)(void* inst);
using CooperLoadSdkFn = int (*)(void* self);
using P2PCheckCpuFn = bool (*)(void* self);
using PerfMonInitFn = void (*)(void* self);
using ApmWrapperInitFn = void (*)(void* self);
using WebDbOpenFn = void (*)(void* self, const char* path);
using SqliteExecCallback = int (*)(void* arg, int cols, char** vals, char** names);
using SqliteExecFn = int (*)(void* db, const char* sql, SqliteExecCallback cb, void* arg, char** errMsg);

// MSVC x64 std::wstring and std::vector<uint8_t> layouts for the scheme resource loader.
struct MsvcWString {
    union {
        wchar_t buf[8];
        wchar_t* ptr;
    };
    size_t size;
    size_t cap;
    const wchar_t* data() const { return cap > 7 ? ptr : buf; }
};

struct MsvcByteVector {
    uint8_t* first;
    uint8_t* last;
    uint8_t* cap;
};

using LoadResourceFn = bool (*)(void* self, const MsvcWString* url, MsvcByteVector* outVec);
using OnBeforeCmdLineFn = void (*)(void* self, const void* processType, void** cmdLineRef);
using CefStrCtorFn = void* (*)(void* self, const char* s);
using CefStrDtorFn = void (*)(void* self);
using BiLogStorageInitFn = bool (*)(void* self);

LogMultiFn g_origLogMulti = nullptr;
SubmitHintFn g_origSubmitHint = nullptr;
BiOnUploadFn g_origBiOnUpload = nullptr;
ApmReportPerfFn g_origApmReportPerf = nullptr;
ApmTriggerFn g_origApmTrigger = nullptr;
CooperLoadSdkFn g_origCooperLoadSdk = nullptr;
P2PCheckCpuFn g_origP2PCheckCpu = nullptr;
PerfMonInitFn g_origPerfMonInit = nullptr;
ApmWrapperInitFn g_origApmWrapperInit = nullptr;
WebDbOpenFn g_origWebDbOpen = nullptr;
SqliteExecFn g_sqliteExec = nullptr;
LoadResourceFn g_origLoadResource = nullptr;
OnBeforeCmdLineFn g_origOnBeforeCmdLine = nullptr;
CefStrCtorFn g_cefStrCtor = nullptr;
CefStrDtorFn g_cefStrDtor = nullptr;
BiLogStorageInitFn g_origBiLogStorageInit = nullptr;
volatile int32_t* g_minLogLevelPtr = nullptr;
std::atomic<int32_t> g_savedMinLogLevel{0};

constexpr int32_t kNativeLogFatal = 3;

constexpr char kWalSwitchPragmas[] =
    "PRAGMA busy_timeout=5000; PRAGMA journal_mode=WAL;";
constexpr char kWalTunePragmas[] =
    "PRAGMA synchronous=NORMAL; PRAGMA journal_size_limit=4194304; PRAGMA wal_autocheckpoint=200;";
constexpr char kWalDisablePragmas[] =
    "PRAGMA busy_timeout=5000; PRAGMA journal_mode=DELETE;";

void syncNativeLogLevel() {
    if (!g_minLogLevelPtr) return;
    bool mute = isFeatureEnabled(OptimizePerf);
    int32_t want = mute ? kNativeLogFatal : g_savedMinLogLevel.load(std::memory_order_acquire);
    InterlockedExchange(reinterpret_cast<volatile LONG*>(g_minLogLevelPtr), static_cast<LONG>(want));
    if (g_shared) InterlockedExchange(&g_shared->nativeLogMuted, mute ? 1 : 0);
}

void hookSetMinLogLevel(int32_t level) {
    int32_t clamped = level < kNativeLogFatal ? level : kNativeLogFatal;
    g_savedMinLogLevel.store(clamped, std::memory_order_release);
    syncNativeLogLevel();
}

bool hookBiLogStorageInit(void* self) {
    // Returning false cleanly exits AddLog/Zip/Send before touching Log\Upload\bilog.zip.*.
    if (isFeatureEnabled(BlockTelemetry)) {
        InterlockedIncrement(&g_shared->biStorageBlockedCount);
        return false;
    }
    return g_origBiLogStorageInit(self);
}

void hookLogMulti(void* controller, const void* batch) {
    // The caller owns the batch. Drop it before the SDK can queue it.
    if (isFeatureEnabled(BlockTelemetry)) {
        InterlockedIncrement(&g_shared->biBlockedCount);
        return;
    }
    g_origLogMulti(controller, batch);
}

int hookBiOnUpload(void* self, const char* url, const char** files, int count, int* outFailed) {
    // Returning 0 tells the logging SDK no files failed so old queued batches are dropped instead of retried.
    if (isFeatureEnabled(BlockTelemetry)) {
        InterlockedIncrement(&g_shared->biUploadBlockedCount);
        return 0;
    }
    return g_origBiOnUpload(self, url, files, count, outFailed);
}

int hookApmReportPerf(void* inst, const char* data, int len) {
    if (isFeatureEnabled(BlockTelemetry)) {
        InterlockedIncrement(&g_shared->apmBlockedCount);
        return 0;
    }
    return g_origApmReportPerf(inst, data, len);
}

int hookApmTrigger(void* inst) {
    if (isFeatureEnabled(BlockTelemetry)) {
        InterlockedIncrement(&g_shared->apmBlockedCount);
        return 0;
    }
    return g_origApmTrigger(inst);
}

void hookSubmitHint(void* manager, const void* hint) {
    if (hint) {
        // Bridge enum: 0=together_invite, 1=VIP_increase, 2=daysong_notify, 3=feature_notify, 4=immersive_push_notify.
        int32_t type;
        memcpy(&type, hint, sizeof(type));
        if (type == 1 && isFeatureEnabled(BlockPromoPopups)) {
            InterlockedIncrement(&g_shared->vipBlockedCount);
            return;
        }
        if ((type == 2 || type == 3 || type == 4) && isFeatureEnabled(BlockPushToasts)) {
            InterlockedIncrement(&g_shared->pushBlockedCount);
            return;
        }
    }
    g_origSubmitHint(manager, hint);
}

int hookCooperLoadSdk(void* self) {
    // Returning -1 matches the missing-DLL path so the partner promo SDK never loads.
    if (isFeatureEnabled(BlockPromoPopups)) {
        InterlockedIncrement(&g_shared->cooperBlockedCount);
        return -1;
    }
    return g_origCooperLoadSdk(self);
}

bool hookP2PCheckCpu(void* self) {
    // Returning false makes P2P init skip the P2P SDK cleanly and stream from CDN.
    if (isFeatureEnabled(BlockP2P)) {
        InterlockedIncrement(&g_shared->p2pBlockedCount);
        return false;
    }
    return g_origP2PCheckCpu(self);
}

void hookPerfMonInit(void* self) {
    if (isFeatureEnabled(BlockTelemetry)) {
        InterlockedIncrement(&g_shared->perfMonBlockedCount);
        return;
    }
    g_origPerfMonInit(self);
}

void hookApmWrapperInit(void* self) {
    // Mark initialized with a null instance so callers skip APM without opening its SQLite DB.
    if (isFeatureEnabled(BlockTelemetry)) {
        if (self) {
            auto* bytes = static_cast<uint8_t*>(self);
            *reinterpret_cast<void**>(bytes) = nullptr;
            bytes[0x48] = 1;
            bytes[0x49] = 0;
            bytes[0x4a] = 0;
        }
        InterlockedIncrement(&g_shared->apmInitBlockedCount);
        return;
    }
    g_origApmWrapperInit(self);
}

struct JournalModeCheck {
    const char* want;
    bool matched;
};

int journalModeCallback(void* arg, int cols, char** vals, char**) {
    auto* check = static_cast<JournalModeCheck*>(arg);
    if (check && cols > 0 && vals && vals[0] && _stricmp(vals[0], check->want) == 0) {
        check->matched = true;
    }
    return 0;
}

struct BusyTimeoutRead {
    int value;
    bool ok;
};

int busyTimeoutCallback(void* arg, int cols, char** vals, char**) {
    auto* out = static_cast<BusyTimeoutRead*>(arg);
    if (out && cols > 0 && vals && vals[0]) {
        char* end = nullptr;
        long parsed = strtol(vals[0], &end, 10);
        if (end != vals[0] && *end == '\0' && parsed >= 0 && parsed <= 2147483647L) {
            out->value = static_cast<int>(parsed);
            out->ok = true;
        }
    }
    return 0;
}

void restoreBusyTimeout(void* db, const BusyTimeoutRead& saved) {
    if (!saved.ok) return;
    char sql[48];
    snprintf(sql, sizeof(sql), "PRAGMA busy_timeout=%d;", saved.value);
    g_sqliteExec(db, sql, nullptr, nullptr, nullptr);
}

bool isWebDbPath(const char* path) {
    if (!path) return false;
    constexpr char kName[] = "webdb.dat";
    constexpr size_t kNameLen = sizeof(kName) - 1;
    const size_t len = strlen(path);
    if (len < kNameLen) return false;
    if (len > kNameLen) {
        char sep = path[len - kNameLen - 1];
        if (sep != '\\' && sep != '/') return false;
    }
    return _stricmp(path + len - kNameLen, kName) == 0;
}

void hookWebDbOpen(void* self, const char* path) {
    g_origWebDbOpen(self, path);
    if (!self || !g_sqliteExec || !isWebDbPath(path)) return;
    void* db = *reinterpret_cast<void**>(static_cast<uint8_t*>(self) + 8);
    if (!db) return;

    if (isFeatureEnabled(OptimizeStorage)) {
        BusyTimeoutRead savedTimeout{0, false};
        g_sqliteExec(db, "PRAGMA busy_timeout;", &busyTimeoutCallback, &savedTimeout, nullptr);
        JournalModeCheck check{"wal", false};
        if (g_sqliteExec(db, kWalSwitchPragmas, &journalModeCallback, &check, nullptr) == 0 && check.matched) {
            // Only apply synchronous=NORMAL once journal_mode=WAL actually succeeded.
            g_sqliteExec(db, kWalTunePragmas, nullptr, nullptr, nullptr);
            if (g_shared) InterlockedIncrement(&g_shared->webDbWalCount);
        }
        restoreBusyTimeout(db, savedTimeout);
    } else {
        // Leave untouched unless webdb.dat is actually in WAL mode from an earlier run.
        JournalModeCheck current{"wal", false};
        if (g_sqliteExec(db, "PRAGMA journal_mode;", &journalModeCallback, &current, nullptr) != 0 || !current.matched) {
            return;
        }
        BusyTimeoutRead savedTimeout{0, false};
        g_sqliteExec(db, "PRAGMA busy_timeout;", &busyTimeoutCallback, &savedTimeout, nullptr);
        JournalModeCheck reverted{"delete", false};
        if (g_sqliteExec(db, kWalDisablePragmas, &journalModeCallback, &reverted, nullptr) == 0 && reverted.matched) {
            if (g_shared) InterlockedIncrement(&g_shared->webDbRevertCount);
        }
        restoreBusyTimeout(db, savedTimeout);
    }
}

bool isCssResourceUrl(const MsvcWString* url) {
    if (!url || url->size < 16 || url->size > 2048 || url->cap < url->size) return false;
    const wchar_t* w = url->data();
    if (!w) return false;
    size_t n = url->size;
    for (size_t i = 0; i < n; ++i) {
        if (w[i] == L'?' || w[i] == L'#') {
            n = i;
            break;
        }
    }
    if (n < 16) return false;
    if (!(w[n - 4] == L'.' &&
          (w[n - 3] | 32) == L'c' &&
          (w[n - 2] | 32) == L's' &&
          (w[n - 1] | 32) == L's')) {
        return false;
    }
    // Restrict to NCM's own packaged stylesheets rather than arbitrary third-party/user CSS.
    for (size_t i = 0; i + 12 <= n; ++i) {
        if ((w[i] == L'/' || w[i] == L'\\') &&
            (w[i + 1] | 32) == L'p' && (w[i + 2] | 32) == L'u' && (w[i + 3] | 32) == L'b' &&
            (w[i + 4] == L'/' || w[i + 4] == L'\\') &&
            (w[i + 5] | 32) == L's' && (w[i + 6] | 32) == L't' && (w[i + 7] | 32) == L'y' &&
            (w[i + 8] | 32) == L'l' && (w[i + 9] | 32) == L'e' && (w[i + 10] | 32) == L's' &&
            (w[i + 11] == L'/' || w[i + 11] == L'\\')) {
            return true;
        }
    }
    return false;
}

inline bool isCssCommentBoundary(const uint8_t* first, const uint8_t* hit) {
    if (hit == first) return true;
    uint8_t prev = hit[-1];
    return prev == '\n' || prev == '\r' || prev == ' ' || prev == '\t' || prev == '}' || prev == ';';
}

// Strip massive inline base64 CSS sourcemaps in-place before the scheme handler hands the buffer to CEF.
bool hookLoadResource(void* self, const MsvcWString* url, MsvcByteVector* outVec) {
    bool ok = g_origLoadResource(self, url, outVec);
    if (!ok || !isFeatureEnabled(OptimizePerf) || !outVec || !isCssResourceUrl(url)) {
        return ok;
    }
    uint8_t* first = outVec->first;
    uint8_t* last = outVec->last;
    if (!first || !last || last < first || outVec->cap < last) return ok;

    constexpr char kTag[] = "/*# sourceMappingURL=data:";
    constexpr size_t kTagLen = sizeof(kTag) - 1;
    const size_t total = static_cast<size_t>(last - first);
    if (total < kTagLen + 2) return ok;

    uint8_t* src = first;
    uint8_t* dst = first;
    size_t removed = 0;

    while (src < last) {
        const size_t rem = static_cast<size_t>(last - src);
        auto* hit = static_cast<uint8_t*>(memchr(src, '/', rem));
        if (!hit) {
            if (dst != src) memmove(dst, src, rem);
            dst += rem;
            break;
        }
        const size_t tail = static_cast<size_t>(last - hit);
        if (tail >= kTagLen + 2 && isCssCommentBoundary(first, hit) &&
            memcmp(hit, kTag, kTagLen) == 0) {
            uint8_t* endSearch = hit + kTagLen;
            uint8_t* closeEnd = nullptr;
            while (endSearch + 1 < last) {
                auto* star = static_cast<uint8_t*>(
                    memchr(endSearch, '*', static_cast<size_t>(last - endSearch - 1)));
                if (!star) break;
                if (star[1] == '/') {
                    closeEnd = star + 2;
                    break;
                }
                endSearch = star + 1;
            }
            if (closeEnd) {
                const size_t keep = static_cast<size_t>(hit - src);
                if (keep > 0 && dst != src) memmove(dst, src, keep);
                dst += keep;
                removed += static_cast<size_t>(closeEnd - hit);
                src = closeEnd;
                continue;
            }
        }
        const size_t advance = static_cast<size_t>((hit + 1) - src);
        if (dst != src) memmove(dst, src, advance);
        dst += advance;
        src = hit + 1;
    }

    if (removed > 0) {
        outVec->last = dst;
        if (g_shared) {
            InterlockedIncrement(&g_shared->cssStrippedCount);
            InterlockedExchangeAdd64(&g_shared->cssSavedBytes, static_cast<LONG64>(removed));
        }
    }
    return ok;
}

void hookOnBeforeCmdLine(void* self, const void* processType, void** cmdLineRef) {
    // Append before calling original because OnBeforeCommandLineProcessing takes CefRefPtr by value
    // and destroys cmdLineRef on return.
    if (isFeatureEnabled(OptimizePerf) && cmdLineRef && *cmdLineRef &&
        g_cefStrCtor && g_cefStrDtor) {
        const wchar_t* rawCmd = GetCommandLineW();
        if (!rawCmd || !wcsstr(rawCmd, L"num-raster-threads")) {
            void* cmdLine = *cmdLineRef;
            auto** vt = *reinterpret_cast<void***>(cmdLine);
            if (vt) {
                alignas(16) uint8_t nameBuf[64] = {};
                alignas(16) uint8_t valBuf[64] = {};
                g_cefStrCtor(nameBuf, "num-raster-threads");
                g_cefStrCtor(valBuf, "2");
                using AppendSwitchWithValueFn = void (*)(void*, const void*, const void*);
                reinterpret_cast<AppendSwitchWithValueFn>(vt[0x78 / sizeof(void*)])(cmdLine, nameBuf, valBuf);
                g_cefStrDtor(valBuf);
                g_cefStrDtor(nameBuf);
                if (g_shared) InterlockedIncrement(&g_shared->cmdLinePatched);
            }
        }
    }
    g_origOnBeforeCmdLine(self, processType, cmdLineRef);
}

IMAGE_THUNK_DATA64* findIatEntry(HMODULE mod, const char* funcName, const char* dllName = nullptr) {
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0) return nullptr;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return nullptr;
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress || !dir.Size) return nullptr;

    auto* desc = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
    for (; desc->Name; ++desc) {
        if (dllName) {
            const char* modName = reinterpret_cast<const char*>(base + desc->Name);
            if (_stricmp(modName, dllName) != 0) continue;
        }
        if (!desc->OriginalFirstThunk || !desc->FirstThunk) continue;
        auto* ilt = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->OriginalFirstThunk);
        auto* iat = reinterpret_cast<IMAGE_THUNK_DATA64*>(base + desc->FirstThunk);
        for (; ilt->u1.AddressOfData; ++ilt, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL64(ilt->u1.Ordinal)) continue;
            auto* byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + ilt->u1.AddressOfData);
            if (strcmp(byName->Name, funcName) == 0) return iat;
        }
    }
    return nullptr;
}

bool patchIatEntry(HMODULE mod, const char* dllName, const char* funcName, void* hookFn, void** outOrig) {
    IMAGE_THUNK_DATA64* entry = findIatEntry(mod, funcName, dllName);
    if (!entry) return false;
    DWORD oldProt = 0;
    if (!VirtualProtect(&entry->u1.Function, sizeof(void*), PAGE_READWRITE, &oldProt)) return false;
    *outOrig = reinterpret_cast<void*>(entry->u1.Function);
    InterlockedExchangePointer(reinterpret_cast<PVOID volatile*>(&entry->u1.Function), hookFn);
    VirtualProtect(&entry->u1.Function, sizeof(void*), oldProt, &oldProt);
    return true;
}

uint32_t installCleanupHooks(HMODULE mod, const uint8_t* imgBase, size_t imgSize,
                             const uint8_t* textBase, size_t textSize) {
    uint32_t mask = 0;
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x97a70,
            "48 89 54 24 10 48 89 4c 24 08 48 81 ec 68 04 00 00 48 8b 05 ?? ?? ?? ?? "
            "48 33 c4 48 89 84 24 58 04 00 00 c7 44 24 20 00 00 00 00 b9 06 00 00 00 "
            "e8 ?? ?? ?? ?? 0f b6 c0 85 c0 75 65")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookLogMulti), 17, reinterpret_cast<void**>(&g_origLogMulti))) {
            mask |= PatchBiReports;
        }
    }
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0xa14b0,
            "44 89 4c 24 20 4c 89 44 24 18 48 89 54 24 10 48 89 4c 24 08 48 81 ec b8 05 00 00 "
            "48 8b 05 ?? ?? ?? ?? 48 33 c4 48 89 84 24 a0 05 00 00 c7 44 24 30 00 00 00 00 "
            "48 8b 8c 24 c0 05 00 00 e8 ?? ?? ?? ?? 88 44 24 34 0f b6 44 24 34 85 c0 0f 85")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookBiOnUpload), 15, reinterpret_cast<void**>(&g_origBiOnUpload))) {
            mask |= PatchBiUploads;
        }
    }
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x1258140,
            "48 89 54 24 10 48 89 4c 24 08 55 57 48 81 ec c8 03 00 00 48 8d 6c 24 20 48 8d 7c 24 20 "
            "b9 8a 00 00 00 b8 cc cc cc cc f3 ab 48 8b 8c 24 e8 03 00 00 c7 85 64 03 00 00 00 00 00 00 "
            "48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 83 3d ?? ?? ?? ?? 00")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookSubmitHint), 19, reinterpret_cast<void**>(&g_origSubmitHint))) {
            mask |= PatchSubmitHint;
        }
    }
    if (patchIatEntry(mod, "wow_net_pylon.dll", "apm_report_network_perf",
                      reinterpret_cast<void*>(&hookApmReportPerf),
                      reinterpret_cast<void**>(&g_origApmReportPerf))) {
        mask |= PatchApmReport;
    }
    if (patchIatEntry(mod, "wow_net_pylon.dll", "apm_trigger_report_data",
                      reinterpret_cast<void*>(&hookApmTrigger),
                      reinterpret_cast<void**>(&g_origApmTrigger))) {
        mask |= PatchApmTrigger;
    }
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x17c140,
            "48 89 5c 24 10 48 89 74 24 18 48 89 7c 24 20 55 48 8d ac 24 60 ff ff ff "
            "48 81 ec a0 01 00 00 48 8b 05 ?? ?? ?? ?? 48 33 c4 48 89 85 90 00 00 00 "
            "48 8b d9 33 f6 89 74 24 20 40 38 71 10 74 07 33 c0")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookCooperLoadSdk), 15, reinterpret_cast<void**>(&g_origCooperLoadSdk))) {
            mask |= PatchCooper360;
        }
    }
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x10d76b0,
            "48 89 4c 24 08 55 57 48 81 ec 08 01 00 00 48 8d 6c 24 20 "
            "48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? e8 ?? ?? ?? ?? "
            "89 45 04 83 7d 04 04 7d 04 32 c0 eb 02 b0 01")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookP2PCheckCpu), 14, reinterpret_cast<void**>(&g_origP2PCheckCpu))) {
            mask |= PatchP2P;
        }
    }
    // Re-enable Chromium window occlusion throttling by skipping ",CalculateNativeWinOcclusion" append.
    if (uint8_t* addr = findWinOcclusionSite(imgBase, imgSize, textBase, textSize)) {
        if (!isFeatureEnabled(OptimizePerf)) {
            mask |= PatchWinOcclusion;
        } else {
            uint8_t nops[16];
            memset(nops, 0x90, sizeof(nops));
            if (writeCode(addr, nops, sizeof(nops))) {
                mask |= PatchWinOcclusion;
            }
        }
    }
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x7f820,
            "48 89 5c 24 10 48 89 74 24 18 57 48 81 ec 70 01 00 00 "
            "33 ff 48 8b f1 89 bc 24 80 01 00 00 e8 ?? ?? ?? ?? "
            "85 c0 0f 8f 86 00 00 00 bf 01 00 00 00")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookPerfMonInit), 18, reinterpret_cast<void**>(&g_origPerfMonInit))) {
            mask |= PatchPerfMonitor;
        }
    }
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x19fb60,
            "48 89 5c 24 10 48 89 74 24 18 48 89 7c 24 20 55 41 56 41 57 "
            "48 8d ac 24 30 fe ff ff 48 81 ec d0 02 00 00 48 8b 05 ?? ?? ?? ?? "
            "48 33 c4 48 89 85 c0 01 00 00 48 8b d9 33 f6 89 74 24 44 "
            "0f b6 41 48 90 84 c0 0f 85 ?? ?? ?? ?? 33 c0 41 be 01 00 00 00 f0 44 0f b0 71 4a")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookApmWrapperInit), 15, reinterpret_cast<void**>(&g_origApmWrapperInit))) {
            mask |= PatchApmInit;
        }
    }
    if (uint8_t* execAddr = findPattern(
            imgBase, textBase, textSize, 0x8fd7d0,
            "48 89 5c 24 10 48 89 74 24 18 57 48 83 ec 30 "
            "48 8b 19 48 8b f2 48 8b f9 48 85 db 75")) {
        // Check the argument setup and callee before using the interior sqlite3_exec call.
        constexpr uint8_t sqlCallSetup[] = {
            0x48, 0xc7, 0x44, 0x24, 0x20, 0x00, 0x00, 0x00, 0x00,
            0x45, 0x33, 0xc0, 0x48, 0x8b, 0xd6, 0xe8
        };
        constexpr uint8_t sqliteExecEntry[] = {
            0x4c, 0x89, 0x4c, 0x24, 0x20, 0x4c, 0x89, 0x44, 0x24, 0x18, 0x48, 0x89, 0x4c, 0x24, 0x08,
            0x53, 0x55, 0x56, 0x57, 0x41, 0x55, 0x41, 0x56, 0x48, 0x81, 0xec, 0x88, 0x00, 0x00, 0x00
        };
        const uint8_t* textEnd = textBase + textSize;
        constexpr size_t callEnd = 0x68 + 5;
        if (static_cast<size_t>(textEnd - execAddr) >= callEnd &&
            memcmp(execAddr + callEnd - sizeof(int32_t) - sizeof(sqlCallSetup), sqlCallSetup, sizeof(sqlCallSetup)) == 0) {
            int32_t rel = 0;
            memcpy(&rel, execAddr + 0x69, sizeof(rel));
            const intptr_t targetOffset = (execAddr + callEnd - textBase) + rel;
            if (targetOffset >= 0 && static_cast<size_t>(targetOffset) <= textSize - sizeof(sqliteExecEntry)) {
                const uint8_t* target = textBase + targetOffset;
                if (memcmp(target, sqliteExecEntry, sizeof(sqliteExecEntry)) == 0) {
                    g_sqliteExec = reinterpret_cast<SqliteExecFn>(target);
                }
            }
        }
    }
    if (g_sqliteExec) {
        if (uint8_t* addr = findPattern(
                imgBase, textBase, textSize, 0x12de7b0,
                "48 89 54 24 10 48 89 4c 24 08 55 57 48 81 ec 98 05 00 00 "
                "48 8d 6c 24 30 48 8d 7c 24 30 b9 fa 00 00 00 b8 cc cc cc cc f3 ab "
                "48 8b 8c 24 b8 05 00 00 48 8b 05 ?? ?? ?? ?? 48 33 c5 "
                "48 89 85 58 05 00 00 c7 85 14 05 00 00 00 00 00 00 "
                "48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? "
                "48 83 bd 88 05 00 00 00 75 05 e9 ?? ?? ?? ?? "
                "48 8b 85 80 05 00 00 48 83 c0 10")) {
            if (installDetour(addr, reinterpret_cast<void*>(&hookWebDbOpen), 19, reinterpret_cast<void**>(&g_origWebDbOpen))) {
                mask |= PatchWebDbOpen;
            }
        }
    }
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0xd649e0,
            "4c 89 44 24 18 48 89 54 24 10 48 89 4c 24 08 55 57 b8 d8 1a 00 00 "
            "e8 ?? ?? ?? ?? 48 2b e0 48 8d 6c 24 40 48 8d 7c 24 40 b9 26 05 00 00 "
            "b8 cc cc cc cc f3 ab 48 8b 8c 24 f8 1a 00 00 48 8b 05 ?? ?? ?? ?? 48 33 c5 "
            "48 89 85 80 1a 00 00 c7 85 44 1a 00 00 00 00 00 00 48 8d 0d ?? ?? ?? ?? e8")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookLoadResource), 15, reinterpret_cast<void**>(&g_origLoadResource))) {
            mask |= PatchCssSourcemap;
        }
    }
    // Locate OnBeforeCommandLineProcessing uniquely and verify the UTF-8 CefString ctor/dtor
    // prologues plus CefCommandLine::AppendSwitchWithValue vtable slot +0x78 (3.1.46).
    if (uint8_t* cand = findPattern(
            imgBase, textBase, textSize, 0xd940a0,
            "4c 89 44 24 18 48 89 54 24 10 48 89 4c 24 08 55 57 b8 68 10 00 00 "
            "e8 ?? ?? ?? ?? 48 2b e0 48 8d 6c 24 20 48 8d 7c 24 20 b9 f2 02 00 00 "
            "b8 cc cc cc cc f3 ab 48 8b 8c 24 88 10 00 00 48 8b 05 ?? ?? ?? ?? 48 33 c5 "
            "48 89 85 38 10 00 00 c7 85 04 10 00 00 00 00 00 00 "
            "48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8b 85 60 10 00 00 0f b6 80 30 01 00 00 85 c0")) {
        int16_t ctorSig[128];
        int16_t dtorSig[48];
        // Include the byte-width strlen loop (cmp byte ptr [rdx+r8], al) to distinguish the UTF-8
        // CefString(const char*) overload from the UTF-16 CefString(const wchar_t*) overload.
        size_t ctorLen = parsePattern(
            "40 53 48 83 ec 50 48 8b 05 ?? ?? ?? ?? 48 33 c4 48 89 44 24 40 "
            "48 8d 05 ?? ?? ?? ?? 48 8b d9 48 89 01 33 c0 48 89 41 08 88 41 10 48 85 d2 "
            "0f 84 ?? ?? ?? ?? 0f 57 c0 48 89 44 24 30 0f 11 44 24 20 48 89 44 24 38 "
            "49 c7 c0 ff ff ff ff 0f 1f 00 49 ff c0 42 38 04 02 75 f7",
            ctorSig, sizeof(ctorSig) / sizeof(ctorSig[0]));
        size_t dtorLen = parsePattern(
            "40 53 48 83 ec 20 48 8d 05 ?? ?? ?? ?? 48 8b d9 48 89 01 "
            "48 8b 49 08 48 85 c9 74 26 80 7b 10 00",
            dtorSig, sizeof(dtorSig) / sizeof(dtorSig[0]));
        const uint8_t* textEnd = textBase + textSize;
        if (ctorLen > 0 && dtorLen > 0 && static_cast<size_t>(textEnd - cand) >= 0xB60 &&
            cand[0xB02] == 0xE8 && cand[0xB4E] == 0xFF && cand[0xB4F] == 0x50 &&
            cand[0xB50] == 0x78 && cand[0xB59] == 0xE8) {
            int32_t relCtor = 0, relDtor = 0;
            memcpy(&relCtor, cand + 0xB03, sizeof(relCtor));
            memcpy(&relDtor, cand + 0xB5A, sizeof(relDtor));
            const intptr_t ctorOff = (cand + 0xB02 + 5 - textBase) + relCtor;
            const intptr_t dtorOff = (cand + 0xB59 + 5 - textBase) + relDtor;
            if (ctorOff >= 0 && static_cast<size_t>(ctorOff) <= textSize - ctorLen &&
                dtorOff >= 0 && static_cast<size_t>(dtorOff) <= textSize - dtorLen) {
                const uint8_t* ctor = textBase + ctorOff;
                const uint8_t* dtor = textBase + dtorOff;
                if (matchPatternAt(ctor, ctorSig, ctorLen) &&
                    matchPatternAt(dtor, dtorSig, dtorLen)) {
                    g_cefStrCtor = reinterpret_cast<CefStrCtorFn>(const_cast<uint8_t*>(ctor));
                    g_cefStrDtor = reinterpret_cast<CefStrDtorFn>(const_cast<uint8_t*>(dtor));
                    if (installDetour(cand, reinterpret_cast<void*>(&hookOnBeforeCmdLine), 15,
                                      reinterpret_cast<void**>(&g_origOnBeforeCmdLine))) {
                        mask |= PatchCmdLine;
                    }
                }
            }
        }
    }
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x484a30,
            "48 89 4c 24 08 55 57 48 81 ec a8 0f 00 00 48 8d 6c 24 30 48 8d 7c 24 30 "
            "b9 be 02 00 00 b8 cc cc cc cc f3 ab 48 8b 8c 24 c8 0f 00 00 "
            "48 8b 05 ?? ?? ?? ?? 48 33 c5 48 89 85 68 0f 00 00 "
            "c7 85 04 0f 00 00 00 00 00 00 48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? "
            "48 8b 8d 90 0f 00 00 e8 ?? ?? ?? ?? 0f b6 c0 85 c0 74 07 b0 01 e9")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookBiLogStorageInit), 14,
                          reinterpret_cast<void**>(&g_origBiLogStorageInit))) {
            mask |= PatchBiLogStorage;
        }
    }
    // Mute native LOG(INFO/WARNING/ERROR) writes to cloudmusic.elog under OptimizePerf by
    // raising Chromium's g_min_log_level to LOG_FATAL (3) and replacing the 17-byte setter.
    {
        uint8_t* setAddr = findPattern(
            imgBase, textBase, textSize, 0x60a430,
            "b8 03 00 00 00 3b c8 0f 4c c1 89 05 ?? ?? ?? ?? c3");
        uint8_t* getAddr = findPattern(
            imgBase, textBase, textSize, 0x609ad0,
            "8b 05 ?? ?? ?? ?? c3 cc cc cc cc cc cc cc cc cc "
            "48 83 ec 38 48 8b c1 48 8b 0d ?? ?? ?? ?? 48 85 c9 74 1d");
        if (setAddr && getAddr) {
            int32_t setDisp = 0, getDisp = 0;
            memcpy(&setDisp, setAddr + 12, sizeof(setDisp));
            memcpy(&getDisp, getAddr + 2, sizeof(getDisp));
            uint8_t* setTarget = setAddr + 16 + setDisp;
            uint8_t* getTarget = getAddr + 6 + getDisp;
            if (setTarget == getTarget) {
                g_minLogLevelPtr = reinterpret_cast<volatile int32_t*>(setTarget);
                int32_t cur = static_cast<int32_t>(
                    InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(g_minLogLevelPtr), 0, 0));
                g_savedMinLogLevel.store(cur, std::memory_order_release);
                uint8_t jmpHook[17];
                memset(jmpHook, 0x90, sizeof(jmpHook));
                jmpHook[0] = 0xFF;
                jmpHook[1] = 0x25;
                jmpHook[2] = 0x00;
                jmpHook[3] = 0x00;
                jmpHook[4] = 0x00;
                jmpHook[5] = 0x00;
                uint64_t hookAddr = reinterpret_cast<uint64_t>(&hookSetMinLogLevel);
                memcpy(jmpHook + 6, &hookAddr, sizeof(hookAddr));
                if (writeCode(setAddr, jmpHook, sizeof(jmpHook))) {
                    syncNativeLogLevel();
                    mask |= PatchNativeLogLevel;
                } else {
                    g_minLogLevelPtr = nullptr;
                }
            }
        }
    }
    return mask;
}

uint32_t installAudioHooks(const uint8_t* imgBase, size_t imgSize,
                           const uint8_t* textBase, size_t textSize,
                           uint8_t* readFrameSite) {
    if (!readFrameSite) return 0;
    // Verify the RIP-relative DIVSD operand is literally 1000.0 before arming byte patches.
    if (readFrameSite[15] != 0xf2 || readFrameSite[16] != 0x0f ||
        readFrameSite[17] != 0x5e || readFrameSite[18] != 0x05) {
        return 0;
    }
    if (imgSize < sizeof(double)) return 0;
    int32_t divDisp = 0;
    memcpy(&divDisp, readFrameSite + 19, sizeof(divDisp));
    const intptr_t divOff = (readFrameSite + 23 - imgBase) + divDisp;
    if (divOff < 0 || static_cast<size_t>(divOff) > imgSize - sizeof(double)) return 0;
    double divConst = 0.0;
    memcpy(&divConst, imgBase + divOff, sizeof(divConst));
    if (divConst != 1000.0) return 0;

    uint8_t* decodeLoopSite = findPattern(
        imgBase, textBase, textSize, 0x10b1cd4,
        "83 78 6c 00 74 ?? 48 8b 85 ?? ?? 00 00 83 78 68 00 74 ?? 48 8b 85 ?? ?? 00 00 48 83 c0 30 48 8b c8 e8 ?? ?? ?? ?? 48 8b c8 e8 ?? ?? ?? ?? f2 0f 11 85");
    if (!decodeLoopSite || decodeLoopSite[17] != 0x74) return 0;
    uint32_t mask = 0;

    // 1. Patch AudioDecoder::ReadFrame double / 1000.0 (8-byte DIVSD at +15 -> NOP).
    g_patchReadFrameDiv.addr = readFrameSite + 15;
    g_patchReadFrameDiv.len = 8;
    memcpy(g_patchReadFrameDiv.orig, g_patchReadFrameDiv.addr, 8);
    memset(g_patchReadFrameDiv.patched, 0x90, 8);

    // 2. Patch AudioStream::DecodeLoop field_0x68 JE (2-byte JE at +17 -> NOP).
    g_patchDecodeLoopPts.addr = decodeLoopSite + 17;
    g_patchDecodeLoopPts.len = 2;
    memcpy(g_patchDecodeLoopPts.orig, g_patchDecodeLoopPts.addr, 2);
    memset(g_patchDecodeLoopPts.patched, 0x90, 2);

    // 3. Hook AudioStream::Seek (20-byte clean prologue).
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x10b1e90,
            "f2 0f 11 4c 24 10 48 89 4c 24 08 55 57 48 81 ec 28 01 00 00 48 8d 6c 24 20 48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8b 85 20 01 00 00 48 83 c0 38 48 8b c8 e8")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookStreamSeek), 20, reinterpret_cast<void**>(&g_origStreamSeek))) {
            mask |= PatchStreamSeek;
        }
    }

    // 4. Hook AudioStream::CheckSeek (15-byte clean prologue; stack frame grew 0xf8->0x108 at 3.1.10).
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x10b0100,
            "4c 89 44 24 18 48 89 54 24 10 48 89 4c 24 08 55 57 48 81 ec ?? ?? 00 00 48 8d 6c 24 20 48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8b 85 ?? ?? 00 00 83 78 40 01 0f 85")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookStreamCheckSeek), 15, reinterpret_cast<void**>(&g_origStreamCheckSeek))) {
            mask |= PatchStreamCheck;
        }
    }
    if ((mask & (PatchStreamSeek | PatchStreamCheck)) != (PatchStreamSeek | PatchStreamCheck)) return mask;

    // 5. Hook DirectSound::Reset (14-byte clean prologue).
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x1085e80,
            "48 89 4c 24 08 55 57 48 81 ec 78 02 00 00 48 8d 6c 24 20 c7 85 24 02 00 00 00 00 00 00 48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8b 85 70 02 00 00 48 c7 80 68 01 00 00 00 00 00 00")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookDsReset), 14, reinterpret_cast<void**>(&g_origDsReset))) {
            mask |= PatchDsReset;
        }
    }

    // 6. Hook DirectSound::WaitPlay (14-byte clean prologue).
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x1086ef0,
            "48 89 4c 24 08 55 57 48 81 ec b8 03 00 00 48 8d 6c 24 20 48 8d 7c 24 20 b9 86 00 00 00 b8 cc cc cc cc f3 ab 48 8b 8c 24 d8 03 00 00 c7 85 64 03 00 00 00 00 00 00 48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8b 85 b0 03 00 00 48 83 b8 48 01 00 00 00")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookDsWaitPlay), 14, reinterpret_cast<void**>(&g_origDsWaitPlay))) {
            mask |= PatchDsWaitPlay;
        }
    }

    // 7. Hook DirectSound::Write (16-byte clean prologue).
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x1085890,
            "f2 0f 11 5c 24 20 44 89 44 24 18 48 89 54 24 10 48 89 4c 24 08 55 57 48 81 ec 08 01 00 00 48 8d 6c 24 20 48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? f2 0f 10 9d 18 01 00 00 44 8b 85 10 01 00 00 48 8b 95 08 01 00 00 48 8b 8d 00 01 00 00 e8")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookDsWrite), 16, reinterpret_cast<void**>(&g_origDsWrite))) {
            mask |= PatchDsWrite;
        }
    }

    // 8. Hook Wasapi::Reset (14-byte clean prologue).
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x1094360,
            "48 89 4c 24 08 55 57 48 81 ec f8 00 00 00 48 8d 6c 24 20 48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8b 85 f0 00 00 00 48 8b 00 48 8b 8d f0 00 00 00 ff 90 b0 00 00 00 83 f8 02 75 ?? 48 8b 85 f0 00 00 00 48 05 68 01 00 00")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookWasapiReset), 14, reinterpret_cast<void**>(&g_origWasapiReset))) {
            mask |= PatchWasapiReset;
        }
    }

    // 9. Hook Wasapi::GetPosition (14-byte clean prologue).
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x1091240,
            "48 89 4c 24 08 55 57 48 81 ec e8 00 00 00 48 8d 6c 24 20 48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? 48 8b 85 e0 00 00 00 48 8b 00 48 8b 8d e0 00 00 00 ff 90 b0 00 00 00 83 f8 03 75 04 33 c0 eb 0e 48 8b 85 e0 00 00 00 48 8b 80 b8 01 00 00")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookWasapiGetPos), 14, reinterpret_cast<void**>(&g_origWasapiGetPos))) {
            mask |= PatchWasapiGetPos;
        }
    }

    // 10. Hook Wasapi::Write (16-byte clean prologue).
    if (uint8_t* addr = findPattern(
            imgBase, textBase, textSize, 0x1093630,
            "f2 0f 11 5c 24 20 44 89 44 24 18 48 89 54 24 10 48 89 4c 24 08 55 57 "
            "48 81 ec f8 0e 00 00 48 8d 6c 24 20 48 8d 7c 24 20 b9 96 02 00 00 b8 cc cc cc cc f3 ab "
            "48 8b 8c 24 18 0f 00 00 c7 85 a4 0e 00 00 00 00 00 00 48 8d 0d ?? ?? ?? ?? e8 ?? ?? ?? ?? "
            "c7 85 84 00 00 00 00 00 00 00 c7 85 a4 00 00 00 00 00 00 00 c7 85 c4 00 00 00 00 00 00 00 "
            "48 8b 85 f0 0e 00 00 0f b7 80 3c 01 00 00")) {
        if (installDetour(addr, reinterpret_cast<void*>(&hookWasapiWrite), 16, reinterpret_cast<void**>(&g_origWasapiWrite))) {
            mask |= PatchWasapiWrite;
        }
    }

    g_audioPatchMask.store(mask | PatchReadFrameDiv | PatchDecodeLoopPts, std::memory_order_release);
    return mask;
}

bool tryInstallInModule(HMODULE mod) {
    const uint8_t* imgBase = reinterpret_cast<const uint8_t*>(mod);
    const uint8_t* textBase = nullptr;
    size_t textSize = 0;
    size_t imgSize = 0;
    if (!getModuleTextSection(mod, textBase, textSize, &imgSize) || textSize < 4 * 1024 * 1024) return false;

    uint8_t* readFrameSite = findPattern(
        imgBase, textBase, textSize, 0x1051dc6,
        "48 8b 85 ?? ?? 00 00 f2 0f 10 80 88 00 00 00 f2 0f 5e 05 ?? ?? ?? ?? f2 0f 11 85 ?? ?? 00 00 48 8b 85 ?? ?? 00 00 48 63 40 60");
    // Recognize the host even if an upgrade changes the audio engine.
    if (!readFrameSite && !(findIatEntry(mod, "apm_report_network_perf", "wow_net_pylon.dll") &&
                            findIatEntry(mod, "apm_trigger_report_data", "wow_net_pylon.dll"))) return false;

    uint32_t mask = installAudioHooks(imgBase, imgSize, textBase, textSize, readFrameSite);
    mask |= installCleanupHooks(mod, imgBase, imgSize, textBase, textSize);
    {
        CsLock lock(g_patchLock);
        g_basePatchMask = mask;
        g_installMaskReady = true;
    }
    syncBytePatches();
    if (g_shared) {
        InterlockedExchange(&g_shared->mainReady, 1);
    }
    return true;
}

bool scanProcessModulesAndInstall() {
    // Fast path: check cloudmusic.dll directly before enumerating large companions like libcef.dll.
    if (HMODULE hostMod = GetModuleHandleW(L"cloudmusic.dll")) {
        if (tryInstallInModule(hostMod)) return true;
    }

    constexpr DWORD kPathCap = 4096;
    auto* exePath = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), 0, kPathCap * sizeof(wchar_t)));
    if (!exePath) return false;
    DWORD exeLen = GetModuleFileNameW(nullptr, exePath, kPathCap);
    if (exeLen == 0 || exeLen >= kPathCap) {
        HeapFree(GetProcessHeap(), 0, exePath);
        return false;
    }
    wchar_t* slash = wcsrchr(exePath, L'\\');
    if (!slash) {
        HeapFree(GetProcessHeap(), 0, exePath);
        return false;
    }
    size_t dirLen = static_cast<size_t>(slash - exePath + 1);

    DWORD needed = 0;
    if (!EnumProcessModules(GetCurrentProcess(), nullptr, 0, &needed) || needed == 0) {
        HeapFree(GetProcessHeap(), 0, exePath);
        return false;
    }
    DWORD allocBytes = needed + 64 * sizeof(HMODULE);
    auto* mods = static_cast<HMODULE*>(HeapAlloc(GetProcessHeap(), 0, allocBytes));
    auto* modPath = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), 0, kPathCap * sizeof(wchar_t)));
    bool installed = false;
    if (mods && modPath && EnumProcessModules(GetCurrentProcess(), mods, allocBytes, &needed)) {
        DWORD count = (needed < allocBytes ? needed : allocBytes) / sizeof(HMODULE);
        for (DWORD i = 0; i < count; ++i) {
            DWORD len = GetModuleFileNameW(mods[i], modPath, kPathCap);
            if (len == 0 || len >= kPathCap) continue;
            if (_wcsnicmp(modPath, exePath, dirLen) != 0) continue;
            if (tryInstallInModule(mods[i])) {
                installed = true;
                break;
            }
        }
    }
    if (modPath) HeapFree(GetProcessHeap(), 0, modPath);
    if (mods) HeapFree(GetProcessHeap(), 0, mods);
    HeapFree(GetProcessHeap(), 0, exePath);
    return installed;
}

DWORD WINAPI lateInstallThread(LPVOID) {
    for (int i = 0; i < 200; ++i) {
        if (scanProcessModulesAndInstall()) return 0;
        Sleep(50);
    }
    return 0;
}

// Rotate across 4 buffers under g_apiLock so callers copying the result after unlock aren't clobbered.
char g_retBufs[4][2048];
uint32_t g_retBufIdx = 0;

char* __cdecl apiControl(void** args) {
    CsLock lock(g_apiLock);
    char* retBuf = g_retBufs[g_retBufIdx++ & 3u];
    const size_t retBufSize = sizeof(g_retBufs[0]);
    const char* cmd = (args && args[0]) ? static_cast<const char*>(args[0]) : "status";
    if (g_shared) {
        if (strncmp(cmd, "set:", 4) == 0) {
            char* end = nullptr;
            long parsed = (cmd[4] != '\0') ? strtol(cmd + 4, &end, 10) : -1;
            if (!end || *end != '\0' || parsed < 0 || parsed > static_cast<long>(kFeatureMask)) {
                snprintf(retBuf, retBufSize, "{\"ok\":false,\"error\":\"invalid_set\"}");
                return retBuf;
            }
            LONG nextDisabled = static_cast<LONG>(parsed);
            InterlockedExchange(&g_shared->disabledFeatures, nextDisabled);
            savePersistedDisabled(nextDisabled);
        }
        const LONG disabled = sharedValue(g_shared->disabledFeatures);
        const LONG patches = sharedValue(g_shared->patchMask);
        snprintf(
            retBuf, retBufSize,
            "{\"ok\":true,\"mainReady\":%s,\"fixLyricTiming\":%s,\"patches\":%ld,\"missingPatches\":%lu,\"seeks\":%ld,"
            "\"dsResets\":%ld,\"staleDrops\":%ld,\"wasapiResets\":%ld,\"wasapiPos\":%ld,"
            "\"blockTelemetry\":%s,\"blockPromoPopups\":%s,\"blockPushToasts\":%s,\"blockP2P\":%s,"
            "\"optimizePerf\":%s,\"optimizeStorage\":%s,"
            "\"biBlockedCount\":%ld,\"biUploadBlockedCount\":%ld,\"apmBlockedCount\":%ld,"
            "\"vipBlockedCount\":%ld,\"pushBlockedCount\":%ld,\"cooperBlockedCount\":%ld,\"p2pBlockedCount\":%ld,"
            "\"perfMonBlockedCount\":%ld,\"apmInitBlockedCount\":%ld,\"webDbWalCount\":%ld,\"webDbRevertCount\":%ld,"
            "\"cssStrippedCount\":%ld,\"cssSavedKB\":%lld,\"cmdLinePatched\":%ld,"
            "\"biStorageBlockedCount\":%ld,\"nativeLogMuted\":%s,\"unsupportedVersion\":%s}",
            sharedValue(g_shared->mainReady) ? "true" : "false",
            (disabled & FixLyricTiming) ? "false" : "true",
            patches,
            static_cast<unsigned long>(kExpectedPatches & ~static_cast<uint32_t>(patches)),
            sharedValue(g_shared->seekCount),
            sharedValue(g_shared->dsResetCount),
            sharedValue(g_shared->staleDropCount),
            sharedValue(g_shared->wasapiResetCount),
            sharedValue(g_shared->wasapiPosCount),
            (disabled & BlockTelemetry) ? "false" : "true",
            (disabled & BlockPromoPopups) ? "false" : "true",
            (disabled & BlockPushToasts) ? "false" : "true",
            (disabled & BlockP2P) ? "false" : "true",
            (disabled & OptimizePerf) ? "false" : "true",
            (disabled & OptimizeStorage) ? "false" : "true",
            sharedValue(g_shared->biBlockedCount),
            sharedValue(g_shared->biUploadBlockedCount),
            sharedValue(g_shared->apmBlockedCount),
            sharedValue(g_shared->vipBlockedCount),
            sharedValue(g_shared->pushBlockedCount),
            sharedValue(g_shared->cooperBlockedCount),
            sharedValue(g_shared->p2pBlockedCount),
            sharedValue(g_shared->perfMonBlockedCount),
            sharedValue(g_shared->apmInitBlockedCount),
            sharedValue(g_shared->webDbWalCount),
            sharedValue(g_shared->webDbRevertCount),
            sharedValue(g_shared->cssStrippedCount),
            static_cast<long long>(sharedValue64(g_shared->cssSavedBytes) / 1024),
            sharedValue(g_shared->cmdLinePatched),
            sharedValue(g_shared->biStorageBlockedCount),
            sharedValue(g_shared->nativeLogMuted) ? "true" : "false",
            sharedValue(g_shared->unsupportedVersion) ? "true" : "false");
    } else {
        snprintf(retBuf, retBufSize, "{\"ok\":false}");
    }
    return retBuf;
}

const NativeApiType kCtlArgs[1] = {ApiString};

} // namespace

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID lpReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        InitializeCriticalSection(&g_apiLock);
        InitializeCriticalSection(&g_patchLock);
        InitializeCriticalSection(&g_dsLock);
        InitializeCriticalSection(&g_wasapiLock);
        LARGE_INTEGER freq = {};
        if (QueryPerformanceFrequency(&freq)) g_qpcFreq = freq.QuadPart;
    } else if (reason == DLL_PROCESS_DETACH && !lpReserved && !g_dllPinned) {
        if (g_shared) {
            UnmapViewOfFile(g_shared);
            g_shared = nullptr;
        }
        if (g_mapHandle) {
            CloseHandle(g_mapHandle);
            g_mapHandle = nullptr;
        }
        DeleteCriticalSection(&g_wasapiLock);
        DeleteCriticalSection(&g_dsLock);
        DeleteCriticalSection(&g_patchLock);
        DeleteCriticalSection(&g_apiLock);
    }
    return TRUE;
}

bool isSupportedNcmVersion(const PluginAPI* api) {
    if (!api || !api->ncmVersion) return false;
    const uint16_t major = (*api->ncmVersion)[0];
    const uint16_t minor = (*api->ncmVersion)[1];
    const uint16_t patch = (*api->ncmVersion)[2];
    return major == 3 && minor == 1 && patch <= 46;
}

extern "C" __declspec(dllexport) int __cdecl BetterNCMPluginMain(PluginAPI* api) {
    if (!api) return -1;
    // GPU and utility subprocesses never use shared state; skip mapping so they don't pin the kernel section.
    if (!(api->processType & (ProcMain | ProcRenderer))) return 0;

    const bool isMain = (api->processType & ProcMain) != 0;
    if (!initSharedState(isMain)) return -1;

    if (isMain) {
        if (!isSupportedNcmVersion(api)) {
            InterlockedExchange(&g_shared->unsupportedVersion, 1);
        } else {
            // Keep the DLL pinned for process lifetime once host detours and IAT hooks point into it.
            HMODULE pinned = nullptr;
            if (GetModuleHandleExW(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                    reinterpret_cast<LPCWSTR>(&BetterNCMPluginMain), &pinned)) {
                g_dllPinned = true;
            }
            if (!scanProcessModulesAndInstall()) {
                HANDLE th = CreateThread(nullptr, 0, lateInstallThread, nullptr, 0, nullptr);
                if (th) CloseHandle(th);
            }
        }
    }
    if ((api->processType & ProcRenderer) && api->addNativeAPI) {
        api->addNativeAPI(kCtlArgs, 1, "ncm_tweaks.control", &apiControl);
    }
    return 0;
}
