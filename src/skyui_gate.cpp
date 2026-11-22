// SkyUI VR controller gate.
//
// SkyUI VR 1.2.2 forwards every controller poll it receives from SkyrimVRTools straight into
// Scaleform ActionScript, on whatever thread made the poll. Mods that read controller state during
// the player update (for example TrueWield VR) poll from a game job thread. With stock paused
// menus that job does not overlap an open menu; with unpaused menus it does, and SkyUI then runs
// ActionScript on the job thread while the main thread advances the same movie.
//
// The gate replaces SkyUI's registration with SkyrimVRTools (public Register/Unregister API; no
// code bytes are patched). SkyrimVRTools keeps callbacks in a set keyed by function pointer
// (find-then-insert / find-then-erase, no lock), so the swap is done at SKSE kPostLoad, before
// any game thread polls controllers, as SkyUI's own registration is.
//
// Main-thread polls reach SkyUI unchanged. Polls from other threads are copied per device and
// delivered on the SKSE UI task, so SkyUI only runs on the main thread; a copy the main thread has
// since overtaken is dropped (skyui_gate_policy.hpp).
//
// It only acts on the exact SkyUI VR 1.2.2 DLL (file SHA-256 plus the callback entry bytes);
// anything else is left untouched and logged.
#include <SKSE/Impl/PCH.h>
#include <SKSE/SKSE.h>
#include <Windows.h>
#include <bcrypt.h>
#include <openvr.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>
#include "skyui_gate_policy.hpp"

namespace skyuiGate {
namespace {
// SkyUI was built against OpenVR 1.0.12; the copy and hand-off assume the same layout.
static_assert(sizeof(vr::VRControllerState_t) == 64);
static_assert(offsetof(vr::VRControllerState_t, ulButtonPressed) == 8);
static_assert(offsetof(vr::VRControllerState_t, rAxis) == 24);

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
    std::uint32_t size{}, epoch{};
    vr::VRControllerState_t state{};
};

Callback skyui{};
DWORD mainThread{};
std::array<Slot, maxDevices> slots;
std::array<std::atomic<std::uint32_t>, maxDevices> epochs{};  // bumped by the main thread
std::atomic<bool> queued{};
std::atomic<bool> wrongThreadLogged{};
std::atomic<std::uint64_t> mainCalls{}, otherCalls{}, deferred{}, superseded{}, refused{}, wrongThread{};
std::uint64_t lastSummary{}, summarizedCalls{};  // main thread only
HANDLE logHandle = INVALID_HANDLE_VALUE;

void record(const char* line) noexcept {
    if (logHandle == INVALID_HANDLE_VALUE) return;
    DWORD written{};
    WriteFile(logHandle, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
}

void summarize() noexcept {  // main thread only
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
    // seq_cst exchange orders this clear before the fresh loads below (pairs with gate()).
    queued.exchange(false, std::memory_order_seq_cst);
    if (GetCurrentThreadId() != mainThread) {
        ++wrongThread;
        if (!wrongThreadLogged.exchange(true)) record("SKSE UI task ran off the main thread; other-thread polls are dropped\n");
        return;
    }
    for (std::uint32_t i = 0; i < maxDevices; ++i) {
        auto& slot = slots[i];
        if (!slot.fresh.load(std::memory_order_seq_cst)) continue;
        vr::VRControllerState_t copy{};
        std::uint32_t size{}, epoch{};
        AcquireSRWLockExclusive(&slot.lock);
        copy = slot.state;
        size = slot.size;
        epoch = slot.epoch;
        slot.fresh.store(false, std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&slot.lock);
        if (!deliverDeferred(epoch, epochs[i].load(std::memory_order_acquire))) {
            ++superseded;
            continue;
        }
        ++deferred;
        auto out = copy;
        skyui(i, &copy, size, &out);
    }
    summarize();
}

bool gate(vr::TrackedDeviceIndex_t index, const vr::VRControllerState_t* state, std::uint32_t size,
          vr::VRControllerState_t* output) {
    if (!state) return true;
    if (GetCurrentThreadId() == mainThread) {
        ++mainCalls;
        if (trackedDevice(index)) epochs[index].fetch_add(1, std::memory_order_acq_rel);  // before delivery
        skyui(index, state, size, output);
        summarize();
        return true;
    }
    ++otherCalls;
    if (!trackedDevice(index) || !copyableSize(size, sizeof(vr::VRControllerState_t))) {
        ++refused;
        return true;
    }
    auto& slot = slots[index];
    AcquireSRWLockExclusive(&slot.lock);
    slot.state = {};
    std::memcpy(&slot.state, state, size);
    slot.size = size;
    slot.epoch = epochs[index].load(std::memory_order_acquire);
    slot.fresh.store(true, std::memory_order_seq_cst);
    ReleaseSRWLockExclusive(&slot.lock);
    if (!queued.exchange(true, std::memory_order_seq_cst)) {
        const auto* tasks = SKSE::GetTaskInterface();
        bool added = false;
        if (tasks) {
            try {
                tasks->AddUITask([] { drain(); });
                added = true;
            } catch (...) {}
        }
        if (!added) queued.store(false, std::memory_order_seq_cst);
    }
    return true;
}

// SkyrimVRTools build whose callback container layout was read from disassembly:
// manager+0x28 std::unordered_set<Callback> (FNV-1a hash), list head at +0x30, size at +0x38,
// node {next, prev, value@+0x10}.
constexpr std::array<unsigned char, 32> vrToolsSha256 = {
    0x99, 0x6f, 0x39, 0xf7, 0x84, 0x10, 0x98, 0x54, 0xe1, 0xce, 0x66, 0xbf, 0xcf, 0xa5, 0x0a, 0x9f,
    0x3c, 0xaa, 0x6a, 0x7c, 0xa1, 0x56, 0xf5, 0xe3, 0x34, 0x60, 0x87, 0x88, 0xc4, 0x54, 0x3b, 0x39};

enum class Member { present, absent, unknown };

// Read-only walk of SkyrimVRTools' callback list. SEH keeps a wrong layout from crashing; the
// count must match the stored size exactly or the answer is "unknown".
Member membershipRaw(const void* manager, Callback callback) noexcept {
    __try {
        const auto* object = static_cast<const unsigned char*>(manager);
        const auto head = *reinterpret_cast<const std::uintptr_t* const*>(object + 0x30);
        const auto size = *reinterpret_cast<const std::uint64_t*>(object + 0x38);
        if (!head || size > 64) return Member::unknown;
        bool found = false;
        std::uint64_t count = 0;
        auto node = reinterpret_cast<const std::uintptr_t*>(head[0]);
        while (node != head) {
            if (!node || ++count > size) return Member::unknown;
            if (reinterpret_cast<Callback>(node[2]) == callback) found = true;
            node = reinterpret_cast<const std::uintptr_t*>(node[0]);
        }
        if (count != size) return Member::unknown;
        return found ? Member::present : Member::absent;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return Member::unknown;
    }
}

bool fileMatches(HMODULE module, const std::array<unsigned char, 32>& expected) noexcept {
    std::array<wchar_t, 1024> path{};
    const auto length = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return false;
    const HANDLE file = CreateFileW(path.data(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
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
    return ok && digest == expected;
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
    if (!fileMatches(module, skyuiSha256)) {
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
    const bool verifiable = fileMatches(tools, vrToolsSha256);
    const auto check = [&](Callback cb) { return verifiable ? membershipRaw(manager, cb) : Member::unknown; };
    const auto before = check(skyui);
    if (verifiable && before != Member::present) {
        record("SkyrimVRTools callback list could not be read as expected; SkyUI left unchanged\n");
        return;
    }
    // Register first: if anything went wrong between the two calls SkyUI would see a poll twice,
    // never miss one.
    manager->RegisterControllerStateCB(&gate);
    manager->UnregisterControllerStateCB(skyui);
    if (!verifiable) {
        record("Installed SkyUI VR controller gate (unknown SkyrimVRTools build: removal of SkyUI's own "
               "callback is not verified)\n");
        return;
    }
    const auto skyuiAfter = check(skyui), gateAfter = check(&gate);
    if (skyuiAfter == Member::absent && gateAfter == Member::present) {
        record("Installed SkyUI VR controller gate; verified SkyUI's own callback removed and the gate "
               "registered\n");
        return;
    }
    // Anything else: put SkyUI back exactly as it was and take the gate out.
    manager->RegisterControllerStateCB(skyui);
    manager->UnregisterControllerStateCB(&gate);
    record(check(skyui) == Member::present && check(&gate) == Member::absent
               ? "SkyrimVRTools did not swap the callbacks as expected; SkyUI restored to stock\n"
               : "SkyrimVRTools did not swap the callbacks as expected and stock could not be confirmed\n");
}
}  // namespace skyuiGate
