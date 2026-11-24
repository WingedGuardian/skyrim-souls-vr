// SkyUI VR controller gate.
//
// SkyUI VR 1.2.2 forwards every controller poll it receives from SkyrimVRTools straight into
// Scaleform ActionScript, on whatever thread made the poll. Mods that read controller state during
// the player update (for example TrueWield VR) poll from a game job thread. With stock paused
// menus that job does not overlap an open menu; with unpaused menus it does, and SkyUI then runs
// ActionScript on that thread while the UI (itself processed on Skyrim VR's job threads) advances
// the same movie. Measured in headset play: ~96% of polls SkyUI receives come from such threads.
//
// The gate replaces SkyUI's registration with SkyrimVRTools (public Register/Unregister API; no
// code bytes are patched). SkyrimVRTools keeps callbacks in a set keyed by function pointer
// (find-then-insert / find-then-erase, no lock), so the swap is done at SKSE kPostLoad, before
// any game thread polls controllers, as SkyUI's own registration is.
//
// Every poll, from any thread, is copied into a per-device slot and delivered to SkyUI from the
// SKSE UI task (newest state per device), so SkyUI's script runs only where SKSE runs UI work.
// Each delivery records whether the delivering thread owns the engine's UI locks, so the log shows
// whether that serialization actually holds.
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
#include <RE/M/Misc.h>
#include "skyui_gate_policy.hpp"

namespace skyuiGate {
// Named (not lambdas in the anonymous namespace) so their RTTI names, stored in the DLL by
// std::function, do not depend on the source path: the release DLL rebuilds byte-identically.
struct DrainTask { void operator()() const noexcept; };
struct WarningTask { void operator()() const noexcept; };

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
    std::uint32_t size{};
    vr::VRControllerState_t state{};
};

// Skyrim VR 1.4.15 UI ownership, as read by controller_menus.cpp: the outer critical section and
// the UI singleton's {owner thread, depth} pair at UI+0x158.
constexpr std::uintptr_t uiCriticalSectionRva = 0x318B978, uiSingletonRva = 0x1F83200, uiLockOffset = 0x158;

Callback skyui{};
DWORD startupThread{};
std::uintptr_t engine{};  // set only for the exact Skyrim VR 1.4.15 image
std::array<Slot, maxDevices> slots;
std::atomic<bool> queued{};
std::atomic<std::uint64_t> queuedAt{};
SRWLOCK deliveryLock = SRWLOCK_INIT;  // SkyUI is called by one drain at a time
std::atomic<std::uint64_t> startupPolls{}, otherPolls{}, refused{}, tasks{}, delivered{}, owned{}, unowned{}, contended{}, requeued{};
std::atomic<std::uint64_t> lastSummary{}, summarizedPolls{};
HANDLE logHandle = INVALID_HANDLE_VALUE;

bool expectedEngine(std::uintptr_t base) noexcept {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x800) return false;
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    return pe->Signature == IMAGE_NT_SIGNATURE && pe->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
           pe->FileHeader.TimeDateStamp == 1525340832 && pe->OptionalHeader.SizeOfImage == 60133376;
}

bool deliveringThreadOwnsUi() noexcept {
    if (!engine) return false;
    const auto thread = GetCurrentThreadId();
    const auto* cs = reinterpret_cast<const volatile CRITICAL_SECTION*>(engine + uiCriticalSectionRva);
    const auto ui = *reinterpret_cast<const volatile std::uintptr_t*>(engine + uiSingletonRva);
    if (!ui) return false;
    const auto* lock = reinterpret_cast<const volatile std::uint32_t*>(ui + uiLockOffset);
    return ownsUi(thread, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(cs->OwningThread)),
                  cs->RecursionCount, lock[0], lock[1]);
}

void record(const char* line) noexcept {
    if (logHandle == INVALID_HANDLE_VALUE) return;
    DWORD written{};
    WriteFile(logHandle, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
}

void summarize() noexcept {  // from the UI task
    const auto now = GetTickCount64();
    auto last = lastSummary.load();
    if (now - last < 30000 || !lastSummary.compare_exchange_strong(last, now)) return;
    const auto polls = startupPolls.load() + otherPolls.load();
    if (summarizedPolls.exchange(polls) == polls) return;
    char line[256];
    std::snprintf(line, sizeof(line),
                  "polls startup-thread=%llu other=%llu refused=%llu; UI tasks=%llu delivered=%llu "
                  "(UI locks owned=%llu, not owned=%llu) contended=%llu requeued=%llu\n",
                  static_cast<unsigned long long>(startupPolls.load()), static_cast<unsigned long long>(otherPolls.load()),
                  static_cast<unsigned long long>(refused.load()), static_cast<unsigned long long>(tasks.load()),
                  static_cast<unsigned long long>(delivered.load()), static_cast<unsigned long long>(owned.load()),
                  static_cast<unsigned long long>(unowned.load()), static_cast<unsigned long long>(contended.load()),
                  static_cast<unsigned long long>(requeued.load()));
    record(line);
}

void drain() noexcept {  // SKSE UI task
    // seq_cst exchange orders this clear before the fresh loads below (pairs with gate()).
    queued.exchange(false, std::memory_order_seq_cst);
    ++tasks;
    // UI tasks run on several job threads; never let two of them call SkyUI at once. A drain that
    // finds another one delivering leaves its slots fresh for the next task.
    if (!TryAcquireSRWLockExclusive(&deliveryLock)) {
        ++contended;
        return;
    }
    const bool ownsLocks = deliveringThreadOwnsUi();
    for (std::uint32_t i = 0; i < maxDevices; ++i) {
        auto& slot = slots[i];
        if (!slot.fresh.load(std::memory_order_seq_cst)) continue;
        vr::VRControllerState_t copy{};
        std::uint32_t size{};
        AcquireSRWLockExclusive(&slot.lock);
        copy = slot.state;
        size = slot.size;
        slot.fresh.store(false, std::memory_order_relaxed);
        ReleaseSRWLockExclusive(&slot.lock);
        ++delivered;
        ++(ownsLocks ? owned : unowned);
        auto out = copy;
        skyui(i, &copy, size, &out);
    }
    ReleaseSRWLockExclusive(&deliveryLock);
    summarize();
}

bool gate(vr::TrackedDeviceIndex_t index, const vr::VRControllerState_t* state, std::uint32_t size,
          vr::VRControllerState_t*) {
    if (!state) return true;
    ++(GetCurrentThreadId() == startupThread ? startupPolls : otherPolls);
    if (!trackedDevice(index) || !copyableSize(size, sizeof(vr::VRControllerState_t))) {
        ++refused;
        return true;
    }
    auto& slot = slots[index];
    AcquireSRWLockExclusive(&slot.lock);
    slot.state = {};
    std::memcpy(&slot.state, state, size);
    slot.size = size;
    slot.fresh.store(true, std::memory_order_seq_cst);
    ReleaseSRWLockExclusive(&slot.lock);
    // Queue a drain if none is pending, or if the pending one has not run for 250 ms (a dropped or
    // stalled task must not starve SkyUI for the rest of the session).
    const auto now = GetTickCount64();
    const bool stale = queued.load(std::memory_order_seq_cst) && now - queuedAt.load() > 250;
    if (stale) ++requeued;
    if (!queued.exchange(true, std::memory_order_seq_cst) || stale) {
        queuedAt.store(now);
        const auto* taskInterface = SKSE::GetTaskInterface();
        bool added = false;
        if (taskInterface) {
            try {
                taskInterface->AddUITask(DrainTask{});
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
// Returns true only when the gate is registered and the swap verified.
bool swap(unsigned long startupThreadId) noexcept {
    try {
        if (auto dir = SKSE::log::log_directory()) {
            const auto path = *dir / L"SkyrimSoulsVR-skyui-gate.log";
            // Keep the last session's log (its counts matter after a crash); delete only if it can't be kept.
            const auto previous = *dir / L"SkyrimSoulsVR-skyui-gate.previous.log";
            if (!MoveFileExW(path.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING)) DeleteFileW(path.c_str());
            logHandle = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
        }
    } catch (...) {}
    const HMODULE module = GetModuleHandleW(L"SkyUI-VR.dll");
    if (!module) {
        record("SkyUI VR is not loaded; gate not needed\n");
        return false;
    }
    if (!fileMatches(module, skyuiSha256)) {
        record("SkyUI-VR.dll is not the SkyUI VR 1.2.2 build this gate knows; SkyUI left unchanged\n");
        return false;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(module);
    if (std::memcmp(reinterpret_cast<const void*>(base + callbackRva), callbackEntry, sizeof(callbackEntry))) {
        record("SkyUI controller callback differs in memory; SkyUI left unchanged\n");
        return false;
    }
    auto* registered = *reinterpret_cast<HookManager* const*>(base + hookMgrRva);
    const HMODULE tools = GetModuleHandleW(L"skyrimvrtools.dll");
    const auto get = tools ? reinterpret_cast<HookManager* (*)()>(GetProcAddress(tools, "GetVRHookManager")) : nullptr;
    HookManager* manager = get ? get() : nullptr;
    if (!registered || !manager || manager != registered) {
        record("SkyUI has no SkyrimVRTools controller registration; SkyUI left unchanged\n");
        return false;
    }
    skyui = reinterpret_cast<Callback>(base + callbackRva);
    startupThread = startupThreadId;
    const HMODULE exe = GetModuleHandleW(L"SkyrimVR.exe");  // by name: see controller_menus.cpp install()
    if (const auto image = reinterpret_cast<std::uintptr_t>(exe ? exe : GetModuleHandleW(nullptr));
        image && expectedEngine(image))
        engine = image;
    const bool verifiable = fileMatches(tools, vrToolsSha256);
    const auto check = [&](Callback cb) { return verifiable ? membershipRaw(manager, cb) : Member::unknown; };
    if (!verifiable) {
        record("Unknown SkyrimVRTools build: the callback swap cannot be verified; SkyUI left unchanged\n");
        return false;
    }
    const auto before = check(skyui);
    if (before != Member::present) {
        record("SkyrimVRTools callback list could not be read as expected; SkyUI left unchanged\n");
        return false;
    }
    // Register first so SkyUI is never left without input between the two calls; the check below
    // undoes the swap if it did not come out exactly as intended.
    manager->RegisterControllerStateCB(&gate);
    manager->UnregisterControllerStateCB(skyui);
    const auto skyuiAfter = check(skyui), gateAfter = check(&gate);
    if (skyuiAfter == Member::absent && gateAfter == Member::present) {
        record("Installed SkyUI VR controller gate (all polls via the UI task); verified SkyUI's own callback "
               "removed and the gate registered\n");
        return true;
    }
    // Anything else: put SkyUI back exactly as it was and take the gate out.
    manager->RegisterControllerStateCB(skyui);
    manager->UnregisterControllerStateCB(&gate);
    record(check(skyui) == Member::present && check(&gate) == Member::absent
               ? "SkyrimVRTools did not swap the callbacks as expected; SkyUI restored to stock\n"
               : "SkyrimVRTools did not swap the callbacks as expected and stock could not be confirmed\n");
    return false;
}

}  // namespace

void DrainTask::operator()() const noexcept { drain(); }

void WarningTask::operator()() const noexcept {
    try {
        RE::DebugMessageBox(
            "Skyrim Souls VR: SkyUI VR controller protection is off.\n\n"
            "It needs SkyUI VR 1.2.2 and SkyrimVRTools 2.3-BETA. With other versions, the unpaused Magic "
            "and Inventory menus can crash.\n\nDetails: SkyrimSoulsVR-skyui-gate.log in "
            "Documents/My Games/Skyrim VR/SKSE.");
        record("Warned the player in game that the gate is not installed\n");
    } catch (...) {}
}

bool install(unsigned long startupThreadId) noexcept {
    static std::atomic_flag attempted{};
    if (attempted.test_and_set()) return false;
    const bool installed = swap(startupThreadId);
#ifdef SOULS_FORCE_GATE_WARNING  // test builds only: show the warning on a compatible install
    (void)installed;
    return true;
#else
    return !installed && GetModuleHandleW(L"SkyUI-VR.dll") != nullptr;
#endif
}

void warnPlayer() noexcept {
    const auto* taskInterface = SKSE::GetTaskInterface();
    if (!taskInterface) return;
    try {
        taskInterface->AddUITask(WarningTask{});
    } catch (...) {}
}

}  // namespace skyuiGate
