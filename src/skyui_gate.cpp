// SkyUI VR controller gate.
//
// SkyUI VR 1.2.2 forwards every controller poll it receives from SkyrimVRTools straight into
// Scaleform ActionScript, on whatever thread made the poll. Mods that read controller state during
// the player update (for example TrueWield VR) poll from a game job thread. With stock paused
// menus that job does not overlap an open menu; with unpaused menus it does, and SkyUI then runs
// ActionScript on the job thread while the main thread advances the same movie.
//
// The gate replaces SkyUI's registration with SkyrimVRTools (public Unregister/Register API; no
// code bytes are patched). Main-thread polls reach SkyUI unchanged. Polls from other threads are
// copied, coalesced per controller and delivered on the SKSE UI task, so SkyUI only ever runs on
// the main thread. Packets SkyUI already saw are never replayed out of order.
//
// It only acts on the exact SkyUI VR 1.2.2 DLL (file SHA-256 below, plus the callback entry bytes);
// anything else is left untouched and logged.
#include <SKSE/Impl/PCH.h>
#include <SKSE/SKSE.h>
#include <Windows.h>
#include <bcrypt.h>
#include <openvr.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>
#include "skyui_gate_policy.hpp"

namespace skyuiGate {
namespace {
using Callback = bool (*)(vr::TrackedDeviceIndex_t, const vr::VRControllerState_t*, std::uint32_t,
                          vr::VRControllerState_t*);
using PosesCallback = void (*)();

// SkyrimVRTools OpenVRHookManagerAPI (VRHookAPI.h); only the vtable order matters.
class HookManager {
public:
    virtual bool IsInitialized() = 0;
    virtual void RegisterControllerStateCB(Callback) = 0;
    virtual void RegisterGetPosesCB(PosesCallback) = 0;
    virtual void UnregisterControllerStateCB(Callback) = 0;
    virtual void UnregisterGetPosesCB(PosesCallback) = 0;
    virtual vr::IVRSystem* GetVRSystem() const = 0;
    virtual vr::IVRCompositor* GetVRCompositor() const = 0;
};

// SkyUI VR 1.2.2 (SkyUI-VR.dll, shipped PDB): ControllerStateHook::ControllerStateCB and ::hookMgr.
constexpr std::uintptr_t callbackRva = 0x6680, hookMgrRva = 0x9c020;
constexpr unsigned char callbackEntry[16] = {0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c,
                                             0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57};
constexpr std::array<unsigned char, 32> skyuiSha256 = {
    0x51, 0x07, 0x1b, 0x10, 0x1a, 0x16, 0x60, 0x84, 0x5b, 0xda, 0xc6, 0x8c, 0x97, 0x63, 0xfb, 0x6f,
    0xf5, 0x4a, 0x8a, 0x9b, 0x8f, 0xff, 0xaa, 0x26, 0x33, 0x64, 0x48, 0x3d, 0xd3, 0xda, 0x78, 0x37};

struct Slot {
    SRWLOCK lock = SRWLOCK_INIT;
    std::atomic<bool> fresh{};
    std::uint32_t size{};
    vr::VRControllerState_t state{};
};

Callback skyui{};
DWORD mainThread{};
std::array<Slot, maxDevices> slots;
std::array<Delivered, maxDevices> delivered;  // main thread only
std::atomic<bool> queued{};
std::atomic<std::uint64_t> mainCalls{}, otherCalls{}, deferred{}, superseded{}, refused{}, wrongThread{};
std::uint64_t lastSummary{}, summarizedCalls{};
HANDLE logHandle = INVALID_HANDLE_VALUE;

void record(const char* line) noexcept {
    if (logHandle == INVALID_HANDLE_VALUE) return;
    DWORD written{};
    WriteFile(logHandle, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
}

void summarize() noexcept {  // main thread
    const auto now = GetTickCount64();
    if (now - lastSummary < 30000) return;
    lastSummary = now;
    const auto total = mainCalls.load() + otherCalls.load();
    if (total == summarizedCalls) return;
    summarizedCalls = total;
    char line[256];
    std::snprintf(line, sizeof(line),
                  "polls main=%llu other=%llu; other-thread delivered on UI task=%llu, superseded=%llu, "
                  "refused=%llu, task off main thread=%llu\n",
                  static_cast<unsigned long long>(mainCalls.load()), static_cast<unsigned long long>(otherCalls.load()),
                  static_cast<unsigned long long>(deferred.load()), static_cast<unsigned long long>(superseded.load()),
                  static_cast<unsigned long long>(refused.load()), static_cast<unsigned long long>(wrongThread.load()));
    record(line);
}

void drain() noexcept {  // SKSE UI task
    queued.store(false, std::memory_order_release);
    if (GetCurrentThreadId() != mainThread) {
        ++wrongThread;
        return;
    }
    for (std::uint32_t i = 0; i < maxDevices; ++i) {
        auto& slot = slots[i];
        if (!slot.fresh.load(std::memory_order_acquire)) continue;
        vr::VRControllerState_t copy{};
        std::uint32_t size{};
        AcquireSRWLockExclusive(&slot.lock);
        copy = slot.state;
        size = slot.size;
        slot.fresh.store(false, std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&slot.lock);
        if (!deliverDeferred(delivered[i], copy.unPacketNum)) {
            ++superseded;
            continue;
        }
        markDelivered(delivered[i], copy.unPacketNum);
        ++deferred;
        auto out = copy;
        skyui(i, &copy, size, &out);
    }
}

bool gate(vr::TrackedDeviceIndex_t index, const vr::VRControllerState_t* state, std::uint32_t size,
          vr::VRControllerState_t* output) {
    if (!state) return true;
    if (GetCurrentThreadId() == mainThread) {
        ++mainCalls;
        if (!trackedDevice(index)) return skyui(index, state, size, output);
        if (deliverDirect(delivered[index], state->unPacketNum)) {
            markDelivered(delivered[index], state->unPacketNum);
            skyui(index, state, size, output);
        } else {
            ++superseded;
        }
        summarize();
        return true;
    }
    ++otherCalls;
    if (!trackedDevice(index) || size < sizeof(std::uint32_t) || size > sizeof(vr::VRControllerState_t)) {
        ++refused;
        return true;
    }
    auto& slot = slots[index];
    AcquireSRWLockExclusive(&slot.lock);
    std::memcpy(&slot.state, state, size);
    slot.size = size;
    slot.fresh.store(true, std::memory_order_release);
    ReleaseSRWLockExclusive(&slot.lock);
    if (!queued.exchange(true, std::memory_order_acq_rel)) {
        const auto* tasks = SKSE::GetTaskInterface();
        bool added = false;
        if (tasks) {
            try {
                tasks->AddUITask([] { drain(); });
                added = true;
            } catch (...) {}
        }
        if (!added) queued.store(false, std::memory_order_release);
    }
    return true;
}

bool fileMatches(HMODULE module) noexcept {
    std::array<wchar_t, 1024> path{};
    const auto length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return false;
    const HANDLE file = CreateFileW(path.data(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    std::vector<unsigned char> bytes;
    bool read = GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < (16 << 20);
    if (read) {
        bytes.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD got{};
        read = ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr) && got == bytes.size();
    }
    CloseHandle(file);
    if (!read) return false;
    std::array<unsigned char, 32> digest{};
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    BCRYPT_HASH_HANDLE hash{};
    bool ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0;
    if (ok) {
        ok = BCryptHashData(hash, bytes.data(), static_cast<ULONG>(bytes.size()), 0) == 0 &&
             BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0;
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return ok && digest == skyuiSha256;
}
}  // namespace

void install(unsigned long mainThreadId) noexcept {
    static std::atomic_flag attempted{};
    if (attempted.test_and_set()) return;
    try {
        if (auto dir = SKSE::log::log_directory()) {
            logHandle = CreateFileW((*dir / L"SkyrimSoulsVR-skyui-gate.log").c_str(), GENERIC_WRITE,
                                    FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
    } catch (...) {}
    const HMODULE module = GetModuleHandleW(L"SkyUI-VR.dll");
    if (!module) {
        record("SkyUI VR is not loaded; gate not needed\n");
        return;
    }
    if (!fileMatches(module)) {
        record("SkyUI-VR.dll is not the SkyUI VR 1.2.2 build this gate knows; SkyUI left unchanged\n");
        return;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(module);
    if (std::memcmp(reinterpret_cast<const void*>(base + callbackRva), callbackEntry, sizeof(callbackEntry))) {
        record("SkyUI controller callback differs in memory; SkyUI left unchanged\n");
        return;
    }
    auto* registered = *reinterpret_cast<HookManager* const*>(base + hookMgrRva);
    const HMODULE tools = GetModuleHandleW(L"skyrimvrtools.dll");
    const auto get = tools ? reinterpret_cast<HookManager* (*)()>(GetProcAddress(tools, "GetVRHookManager")) : nullptr;
    HookManager* manager = get ? get() : nullptr;
    if (!registered || !manager || manager != registered) {
        record("SkyUI has no SkyrimVRTools controller registration; SkyUI left unchanged\n");
        return;
    }
    skyui = reinterpret_cast<Callback>(base + callbackRva);
    mainThread = mainThreadId;
    manager->UnregisterControllerStateCB(skyui);
    manager->RegisterControllerStateCB(&gate);
    record("Installed SkyUI VR controller gate: polls from other threads reach SkyUI on the UI task\n");
}
}  // namespace skyuiGate
