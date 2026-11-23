#include <SKSE/Impl/PCH.h>
#include <SKSE/SKSE.h>
#include <RE/I/IMenu.h>
#include <RE/U/UIMessage.h>
#include <RE/U/UI.h>
#include <RE/M/MenuOpenCloseEvent.h>
#include <Windows.h>
#include <intrin.h>
#include <array>
#include <atomic>
#include <bit>
#include <limits>
#include <cstdio>
#include "menu_policy.hpp"
#include "engine_contract.hpp"

namespace controllerMenus {
namespace {
using Process = RE::UI_MESSAGE_RESULTS (*)(RE::IMenu*, RE::UIMessage&);
struct Target {
    const char* name;
    std::uintptr_t vtable, process;
    std::atomic<Process> original{};
    std::atomic<unsigned> samples{};
    unsigned closeSamples{};
    // Accessed only under the engine's message locks. Never dereferenced.
    std::uintptr_t openedIdentity{};
};
Target selector{"TweenMenu", 0x1743F90, 0x8FD790};
Target inventory{"InventoryMenu", 0x1738890, 0x8BA6B0};
Target magic{"MagicMenu", magicVtable, magicProcess};
bool magicInstalled{};
std::uintptr_t image{};
std::atomic<bool> active{};
std::atomic_flag attempted{};
HANDLE logHandle = INVALID_HANDLE_VALUE;

static_assert(offsetof(RE::IMenu, menuFlags) == 0x1c);
static_assert(static_cast<unsigned>(RE::UI_MESSAGE_TYPE::kShow) == 1);
static_assert(static_cast<unsigned>(RE::UI_MESSAGE_RESULTS::kIgnore) == 1);
static_assert(static_cast<unsigned>(RE::UI_MENU_FLAGS::kPausesGame) == pauseBit);
static_assert(static_cast<unsigned>(RE::UI_MENU_FLAGS::kOnStack) == onStackBit);
static_assert((static_cast<unsigned>(RE::UI_MENU_FLAGS::kFreezeFramePause) |
               static_cast<unsigned>(RE::UI_MENU_FLAGS::kFreezeFrameBackground)) == freezeBits);

void record(const char* line) noexcept {
    if (logHandle == INVALID_HANDLE_VALUE) return;
    DWORD written{};
    WriteFile(logHandle, line, static_cast<DWORD>(std::strlen(line)), &written, nullptr);
}

const RE::UI* lockedUi(DWORD thread) noexcept {
    const auto* cs = reinterpret_cast<const volatile CRITICAL_SECTION*>(image + 0x318B978);
    if (reinterpret_cast<std::uintptr_t>(cs->OwningThread) != thread || cs->RecursionCount <= 0) return nullptr;
    auto ui = *reinterpret_cast<const volatile std::uintptr_t*>(image + 0x1F83200);
    if (!ui) return nullptr;
    const auto* lock = reinterpret_cast<const volatile std::uint32_t*>(ui + 0x158);
    return lock[0] == thread && lock[1] != 0 ? reinterpret_cast<const RE::UI*>(ui) : nullptr;
}

using EventSource = RE::BSTEventSource<RE::MenuOpenCloseEvent>;
RE::UI* registeredUi{};

bool offStack(const RE::UI& ui, const RE::IMenu* menu) noexcept {
    return std::none_of(ui.menuStack.begin(), ui.menuStack.end(),
                        [menu](const auto& entry) { return entry.get() == menu; });
}

using DispatchClose = void (*)(EventSource*, const RE::MenuOpenCloseEvent*);
std::atomic<DispatchClose> stockClose{};
std::uint64_t closePatch{};

CloseAction restoreCached(Target& target, const RE::UI& ui, const RE::MenuOpenCloseEvent& event) {
    for (const auto& entry : ui.menuMap) {
        if (entry.first != event.menuName) continue;
        auto* menu = entry.second.menu.get();
        const bool ours = menu && target.openedIdentity == reinterpret_cast<std::uintptr_t>(menu) &&
                          *reinterpret_cast<const std::uintptr_t*>(menu) == image + target.vtable;
        const auto decision = closeAction(ours, ours && offStack(ui, menu),
                                           ours && menu->menuFlags.all(RE::IMenu::Flag::kOnStack));
        if (decision == CloseAction::restoreCached) menu->menuFlags.set(RE::IMenu::Flag::kPausesGame);
        return decision;
    }
    return CloseAction::forget;
}

void __declspec(noinline) dispatchClose(EventSource* source, const RE::MenuOpenCloseEvent* event) {
    const auto incoming = GetLastError();
    const auto original = stockClose.load(std::memory_order_acquire);
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (active.load(std::memory_order_acquire) && caller == image + stockCloseCall + 5 &&
        event && !event->opening) {
        const auto* ui = lockedUi(GetCurrentThreadId());
        if (ui && ui == registeredUi && source == static_cast<EventSource*>(registeredUi)) {
            for (auto* target : {&selector, &inventory, &magic}) {
                if (!target->openedIdentity || std::strcmp(event->menuName.c_str(), target->name)) continue;
                // Native removal already consumed the pause bit. Resolve the cache
                // afresh while both native locks are held, before dispatch can reenter.
                const auto result = restoreCached(*target, *ui, *event);
                if (result != CloseAction::keepWatching) target->openedIdentity = 0;
                if (target->closeSamples++ < 12) {
                    char line[100]{};
                    const char* status = result == CloseAction::restoreCached ? "cache-restored" :
                                         result == CloseAction::forget ? "cache-gone" : "still-on-stack";
                    std::snprintf(line, sizeof(line), "%s close=%s\n", target->name, status);
                    record(line);
                }
                break;
            }
        }
    }
    SetLastError(incoming);
    original(source, event);
}

bool ownsCloseCall() noexcept {
    std::uint64_t live{};
    std::memcpy(&live, reinterpret_cast<const void*>(image + stockCloseCall), sizeof(live));
    return live == closePatch;
}

// The five-byte CALL and the next three bytes occupy one aligned x64 word.
// Verify and exchange the complete word, preserving the trailing instructions.
bool exchangeCloseCall(void* site, std::uint64_t expected, std::uint64_t replacement) noexcept {
    if (reinterpret_cast<std::uintptr_t>(site) % alignof(std::uint64_t)) return false;
    DWORD previous{};
    if (!VirtualProtect(site, sizeof(expected), PAGE_EXECUTE_READWRITE, &previous)) return false;
    auto* word = static_cast<volatile LONG64*>(site);
    const auto old = InterlockedCompareExchange64(word, std::bit_cast<LONG64>(replacement), std::bit_cast<LONG64>(expected));
    const bool exchanged = old == std::bit_cast<LONG64>(expected);
    const bool flushed = !exchanged || FlushInstructionCache(GetCurrentProcess(), site, sizeof(expected));
    DWORD ignored{};
    const bool protectedAgain = VirtualProtect(site, sizeof(expected), previous, &ignored) ||
                                VirtualProtect(site, sizeof(expected), previous, &ignored);
    return exchanged && flushed && protectedAgain;
}

bool prepareCloseCall() {
    auto& trampoline = SKSE::GetTrampoline();
    using Relay = std::array<unsigned char, 14>;
    if (trampoline.free_size() < sizeof(Relay)) return false;
    auto* relay = trampoline.allocate<Relay>();
    const auto site = image + stockCloseCall;
    const auto displacement = reinterpret_cast<std::intptr_t>(relay) - static_cast<std::intptr_t>(site + 5);
    if (displacement < std::numeric_limits<std::int32_t>::min() ||
        displacement > std::numeric_limits<std::int32_t>::max()) return false;
    *relay = {0xFF, 0x25, 0, 0, 0, 0};
    const auto destination = reinterpret_cast<std::uintptr_t>(&dispatchClose);
    std::memcpy(relay->data() + 6, &destination, sizeof(destination));
    if (!FlushInstructionCache(GetCurrentProcess(), relay, sizeof(Relay))) return false;
    auto patch = stockCloseWord;
    const auto relative = static_cast<std::int32_t>(displacement);
    std::memcpy(patch.data() + 1, &relative, sizeof(relative));
    closePatch = std::bit_cast<std::uint64_t>(patch);
    stockClose.store(reinterpret_cast<DispatchClose>(image + stockCloseDispatch), std::memory_order_release);
    return true;
}

bool ownsPair() noexcept;
bool ownsMagic() noexcept;

template<Target& target>
__declspec(noinline) RE::UI_MESSAGE_RESULTS bridge(RE::IMenu* menu, RE::UIMessage& message) {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    const auto result = target.original.load(std::memory_order_acquire)(menu, message);
    if (!active.load(std::memory_order_acquire) || caller != image + stockShowReturn || !menu)
        return result;

    const DWORD outgoing = GetLastError();
    const DWORD thread = GetCurrentThreadId();
    const auto* ui = lockedUi(thread);
    // Only the verified stock insertion owns the strong menu reference and both UI locks.
    const bool installed = &target == &magic ? ownsMagic() : ownsPair();
    if (installed && ui && ui == registeredUi && *reinterpret_cast<const std::uintptr_t*>(menu) == image + target.vtable) {
        const auto before = menu->menuFlags.underlying();
        const bool ownedOpen = target.openedIdentity != 0;
        const bool closeReady = ownsCloseCall();
        const bool menuOffStack = offStack(*ui, menu);
        const auto* messageName = message.menu.c_str();
        const bool nameMatches = std::strcmp(messageName, target.name) == 0;
        const bool ready = !ownedOpen && closeReady && menuOffStack;
        auto after = before;
        const auto action = applyShow(after, message.type.underlying(), static_cast<unsigned>(result),
                                      ready, nameMatches, true);
        if (action == Decision::changed) {
            target.openedIdentity = reinterpret_cast<std::uintptr_t>(menu);
            menu->menuFlags.reset(RE::IMenu::Flag::kPausesGame);
        }
        if (target.samples.fetch_add(1, std::memory_order_relaxed) < 12) {
            char line[256]{};
            std::snprintf(line, sizeof(line),
                          "%s tid=%lu message=%u result=%u decision=%u flags=%x->%x "
                          "name=\"%.40s\" nameMatches=%u ownedOpen=%u offStack=%u closeDispatch=%u\n",
                          target.name, thread, message.type.underlying(), static_cast<unsigned>(result),
                          static_cast<unsigned>(action), before, menu->menuFlags.underlying(),
                          messageName, unsigned(nameMatches), unsigned(ownedOpen), unsigned(menuOffStack),
                          unsigned(closeReady));
            record(line);
        }
    } else if (target.samples.fetch_add(1, std::memory_order_relaxed) < 12) {
        record("Target reached stock insertion without its expected locks or class; forwarded\n");
    }
    SetLastError(outgoing);
    return result;
}

Process& slot(Target& target) noexcept {
    return *reinterpret_cast<Process*>(image + target.vtable + 4 * sizeof(void*));
}

bool ownsPair() noexcept {
    return std::atomic_ref<Process>(slot(selector)).load() == &bridge<selector> &&
           std::atomic_ref<Process>(slot(inventory)).load() == &bridge<inventory>;
}

bool ownsMagic() noexcept {
    return magicInstalled && std::atomic_ref<Process>(slot(magic)).load() == &bridge<magic>;
}

bool exchangeSlot(Target& target, Process expected, Process next) noexcept {
    auto& address = slot(target);
    DWORD prior{};
    if (!VirtualProtect(&address, sizeof(address), PAGE_READWRITE, &prior)) return false;
    const bool exchanged = std::atomic_ref<Process>(address).compare_exchange_strong(expected, next);
    DWORD ignored{};
    if (!VirtualProtect(&address, sizeof(address), prior, &ignored)) {
        // Restore the original protection even when the slot write raced another plugin.
        if (!VirtualProtect(&address, sizeof(address), prior, &ignored)) {
            record("Failed to restore vtable page protection\n");
            return false;
        }
    }
    return exchanged;
}

bool publishPair() noexcept {
    if (!exchangeSlot(selector, selector.original.load(), &bridge<selector>) ||
        !exchangeSlot(inventory, inventory.original.load(), &bridge<inventory>) || !ownsPair()) {
        // A partially published bridge is transparent until both slots are armed.
        for (auto [target, bridgeFunction] : {std::pair{&selector, &bridge<selector>},
                                              std::pair{&inventory, &bridge<inventory>}}) {
            if (std::atomic_ref<Process>(slot(*target)).load() == bridgeFunction &&
                !exchangeSlot(*target, bridgeFunction, target->original.load()))
                record("Inactive forwarding handler retained after publication refusal\n");
        }
        record("Could not publish the controller pair; both inactive\n");
        return false;
    }
    return true;
}

bool publishMagic() noexcept {
    const auto address = image + magic.process;
    if (std::memcmp(reinterpret_cast<const void*>(address), magicEntry, sizeof(magicEntry)) != 0)
        return false;
    const auto original = reinterpret_cast<Process>(address);
    magic.original.store(original, std::memory_order_release);
    return exchangeSlot(magic, original, &bridge<magic>);
}

bool expectedImage(std::uintptr_t base) noexcept {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x800) return false;
    const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    return pe->Signature == IMAGE_NT_SIGNATURE && pe->FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
           pe->FileHeader.TimeDateStamp == 1525340832 && pe->OptionalHeader.SizeOfImage == 60133376;
}

// What the header check saw, for the log (SEH: never fault while describing an odd image).
std::array<char, 96> headerSummary(std::uintptr_t base) noexcept {
    std::array<char, 96> text{};
    unsigned long stamp{}, size{}, offset{};
    bool read = false;
    __try {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        offset = static_cast<unsigned long>(dos->e_lfanew);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 && dos->e_lfanew <= 0x800) {
            const auto* pe = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
            stamp = pe->FileHeader.TimeDateStamp;
            size = pe->OptionalHeader.SizeOfImage;
            read = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (read) std::snprintf(text.data(), text.size(), "TimeDateStamp %lu, SizeOfImage %lu", stamp, size);
    else std::snprintf(text.data(), text.size(), "header unreadable, e_lfanew %lu", offset);
    return text;
}

// The engine contract compares actual code bytes; SEH keeps an unexpected image from faulting here.
bool rangeMatches(std::uintptr_t address, const unsigned char* bytes, std::size_t size) noexcept {
    __try {
        return std::memcmp(reinterpret_cast<const void*>(address), bytes, size) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}

void install(bool unpauseMagic) noexcept {
    if (attempted.test_and_set()) return;
    try {
        if (auto dir = SKSE::log::log_directory()) {
            logHandle = CreateFileW((*dir / L"SkyrimSoulsVR-controller-menus.log").c_str(), GENERIC_WRITE,
                                    FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
    } catch (...) {}
    image = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));
    if (!image) {
        record("Executable module unavailable; controller menus inactive\n");
        return;
    }
    // The header check is informational: the byte-for-byte engine contract below is what decides.
    if (!expectedImage(image)) {
        char line[192]{};
        std::snprintf(line, sizeof(line),
                      "Executable header is not the expected Skyrim VR 1.4.15 one (%s); checking the engine code itself\n",
                      headerSummary(image).data());
        record(line);
    }
    for (const auto& range : engineRanges) {
        if (!rangeMatches(image + range.rva, range.bytes.data(), range.bytes.size())) {
            record("Stock engine contract differs; controller menus inactive\n");
            return;
        }
    }
    for (auto* target : {&selector, &inventory}) {
        const auto original = reinterpret_cast<Process>(image + target->process);
        if (std::atomic_ref<Process>(slot(*target)).load() != original) {
            record("Existing menu handler differs; controller menus inactive\n");
            return;
        }
        target->original.store(original, std::memory_order_release);
    }
    registeredUi = *reinterpret_cast<RE::UI* const*>(image + 0x1F83200);
    if (!registeredUi) { record("UI unavailable at DataLoaded\n"); return; }
    try {
        if (!prepareCloseCall() ||
            !exchangeCloseCall(reinterpret_cast<void*>(image + stockCloseCall),
                               std::bit_cast<std::uint64_t>(stockCloseWord), closePatch)) {
            record("Could not publish the native close bridge; controller menus inactive\n");
            return;
        }
    } catch (...) {
        record("Could not prepare the native close bridge; controller menus inactive\n");
        return;
    }
    if (!publishPair() || !ownsCloseCall()) return;
    // Magic is optional. A foreign Magic handler leaves the accepted pair enabled.
    if (unpauseMagic) magicInstalled = publishMagic();
    active.store(true, std::memory_order_release);
    record("Enabled native TweenMenu and InventoryMenu Show and close; stock UI scheduling\n");
    if (unpauseMagic) record(magicInstalled ? "Enabled native MagicMenu Show and close\n" :
                                            "MagicMenu native contract or handler differs; Magic stays stock\n");
}

bool isActive() noexcept { return active.load(std::memory_order_acquire); }
}

