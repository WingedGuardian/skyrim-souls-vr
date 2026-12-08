#include <SKSE/Impl/PCH.h>
#include <SKSE/SKSE.h>
#include <RE/B/BSModelDB.h>
#include <RE/B/ButtonEvent.h>
#include <RE/G/GFxEvent.h>
#include <RE/G/GFxMovieView.h>
#include <RE/I/IMenu.h>
#include <RE/I/IUIMessageData.h>
#include <RE/L/LockpickingMenu.h>
#include <RE/P/PlayerCharacter.h>
#include <RE/P/PlayerInputHandler.h>
#include <RE/T/ThumbstickEvent.h>
#include <RE/U/UIMessageQueue.h>
#include <RE/U/UIMessage.h>
#include <RE/U/UI.h>
#include <RE/M/MenuEventHandler.h>
#include <RE/M/MenuOpenCloseEvent.h>
#include <Windows.h>
#include <intrin.h>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <limits>
#include <cstdio>
#include "menu_policy.hpp"
#include "controller_focus.hpp"
#include "engine_contract.hpp"
#include "native_contract.hpp"

namespace controllerMenus {
namespace {
using Process = RE::UI_MESSAGE_RESULTS (*)(RE::IMenu*, RE::UIMessage&);

struct TraceCadence {
    std::atomic<std::uint64_t> next{};
    std::atomic<unsigned> samples{};

    bool take(std::uint64_t now, std::uint64_t interval, unsigned limit = 80) noexcept {
        auto boundary = next.load(std::memory_order_relaxed);
        return samples.load(std::memory_order_relaxed) < limit && now >= boundary &&
               next.compare_exchange_strong(boundary, now + interval, std::memory_order_relaxed) &&
               samples.fetch_add(1, std::memory_order_relaxed) < limit;
    }
};

struct Target {
    const char* name;
    std::uintptr_t vtable, process;
    std::span<const unsigned char> entry;
    bool installed{};
    std::atomic<Process> original{};
    std::atomic<unsigned> samples{};
    std::atomic_flag foreignCallerLogged{};
    unsigned closeSamples{};
    std::atomic<bool> traceProcess{};
    TraceCadence traceUpdates{};
    std::atomic<unsigned> traceShows{};
    // Accessed only under the engine's message locks. Never dereferenced.
    std::uintptr_t openedIdentity{};
    RE::RefHandle handle{};
    DistanceClose distanceClose{};
    std::uint64_t nextDistanceSample{};
    bool advanceInstalled{};
    // The verified queue path copies this pointer as an opaque, non-owning tag.
    RE::IUIMessageData closeTag{};
};
Target selector{"TweenMenu", selectorVtable, selectorProcess, selectorEntry};
Target inventory{"InventoryMenu", inventoryVtable, inventoryProcess, inventoryEntry};
Target magic{"MagicMenu", magicVtable, magicProcess, magicEntry};
Target favorites{"FavoritesMenu", favoritesVtable, favoritesProcess, favoritesEntry};
Target container{"ContainerMenu", containerVtable, containerProcess, containerEntry};
Target barter{"BarterMenu", barterVtable, barterProcess, barterEntry};
Target gift{"GiftMenu", giftVtable, giftProcess, giftEntry};
Target book{"Book Menu", bookVtable, bookProcess, bookEntry};
Target lockpicking{"Lockpicking Menu", lockpickingVtable, lockpickingProcess, lockpickingEntry};
Target training{"Training Menu", trainingVtable, trainingProcess, trainingEntry};
Target journal{"Journal Menu", journalVtable, journalProcess, journalEntry};

bool onJournalProbeDesktop() noexcept {
    const auto desktop = GetThreadDesktop(GetCurrentThreadId());
    std::array<wchar_t, 256> name{};
    return desktop && GetUserObjectInformationW(desktop, UOI_NAME, name.data(), sizeof(name), nullptr) &&
           journalProbeDesktop(name.data());
}
constexpr auto targets = std::array{&selector, &inventory, &magic, &favorites, &container, &barter, &gift,
                                    &book, &lockpicking, &training, &journal};
bool paired{};
bool followerContract{};
MenuSettings configuredMenus{};
std::uint64_t hidePatch{};
constexpr auto distanceMenus = std::array{&container, &barter, &gift};
std::uintptr_t image{};
std::atomic<bool> active{};
std::atomic_flag attempted{};
bool followerInputDiagnostics{};
bool followerContextVerified{};
bool followerRoutingEnabled{};
bool dialogueTradeInstalled{};
std::atomic<bool> followerTradeOwnsContext{};
std::uintptr_t followerOpeningIdentity{};  // Native UI message locks only.
enum class FollowerInputState { closed, trade, dialogueAndTrade };
std::atomic<FollowerInputState> followerInputState{};
HANDLE logHandle = INVALID_HANDLE_VALUE;

static_assert(offsetof(RE::IMenu, menuFlags) == 0x1c);
static_assert(static_cast<unsigned>(RE::UI_MESSAGE_TYPE::kShow) == 1);
static_assert(static_cast<unsigned>(RE::UI_MESSAGE_TYPE::kUpdate) == 0);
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

using BookClock = std::chrono::steady_clock;
struct BookOpeningTrace {
    // Protected by the same native UI lock used for the message and movie paths.
    std::uintptr_t identity{};
    BookClock::time_point shown{};
    bool advanced{};
    bool textureReady{};
    bool logTiming{};
    bool updateRequested{};
    bool updateObserved{};
    bool updateQueueBlocked{};
};
BookOpeningTrace bookOpeningTrace{};
bool bookAdvanceTraceInstalled{};
bool bookQueueFallback{};
bool bookTimingEnabled{};
bool bookDeferredEnabled{};
bool lockDeferredEnabled{};
std::uintptr_t lockOpeningIdentity{};  // Native UI message locks only.
std::atomic<std::uintptr_t> lockUpdateOpening{};
bool lockFrameHandoff{};
unsigned bookTimingSamples{};
SRWLOCK journalTabsLock = SRWLOCK_INIT;
JournalTabs journalTabs;
bool journalTabHandoff{};
std::atomic<unsigned> journalTabDeliveries{};
std::atomic<unsigned> journalTabExpirations{};
enum class JournalPhase : unsigned { locks, focus, ready };
std::atomic<unsigned> journalPhases{};
std::atomic<bool> journalTabsOpen{};

void recordJournalPhase(JournalPhase phase, const char* line) noexcept {
    const auto bit = 1u << static_cast<unsigned>(phase);
    if (!(journalPhases.fetch_or(bit, std::memory_order_relaxed) & bit)) record(line);
}

void resetJournalTabs(std::uintptr_t identity = 0) noexcept {
    AcquireSRWLockExclusive(&journalTabsLock);
    journalTabs.reset(identity);
    journalTabsOpen.store(identity != 0, std::memory_order_release);
    ReleaseSRWLockExclusive(&journalTabsLock);
}

double bookElapsedMilliseconds() noexcept {
    return std::chrono::duration<double, std::milli>(BookClock::now() - bookOpeningTrace.shown).count();
}

bool offStack(const RE::UI& ui, const RE::IMenu* menu) noexcept {
    return std::none_of(ui.menuStack.begin(), ui.menuStack.end(),
                        [menu](const auto& entry) { return entry.get() == menu; });
}

void finishBookOpeningTrace(const RE::UI& ui, const RE::MenuOpenCloseEvent& event) noexcept {
    if (!bookOpeningTrace.identity || std::strcmp(event.menuName.c_str(), book.name) ||
        !offStack(ui, reinterpret_cast<const RE::IMenu*>(bookOpeningTrace.identity))) return;
    if (bookOpeningTrace.logTiming && bookOpeningTrace.shown != BookClock::time_point{}) {
        char line[144]{};
        std::snprintf(line, sizeof(line), "Book timing close elapsed_ms=%.3f advance_seen=%u texture_seen=%u\n",
                      bookElapsedMilliseconds(), unsigned(bookOpeningTrace.advanced),
                      unsigned(bookOpeningTrace.textureReady));
        record(line);
    } else if (bookOpeningTrace.logTiming) {
        record("Book timing close: native paused insertion was not witnessed\n");
    }
    bookOpeningTrace = {};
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
        if (decision == CloseAction::restoreCached) {
            menu->menuFlags.set(RE::IMenu::Flag::kPausesGame);
            if (&target == &journal) menu->menuFlags.set(RE::IMenu::Flag::kFreezeFrameBackground);
        }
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
            finishBookOpeningTrace(*ui, *event);
            if (lockOpeningIdentity && !std::strcmp(event->menuName.c_str(), lockpicking.name) &&
                offStack(*ui, reinterpret_cast<const RE::IMenu*>(lockOpeningIdentity))) {
                lockOpeningIdentity = 0;
                lockUpdateOpening.store(0, std::memory_order_release);
            }
            for (auto* target : targets) {
                if (!target->openedIdentity || std::strcmp(event->menuName.c_str(), target->name)) continue;
                // Native removal already consumed the pause bit. Resolve the cache
                // afresh while both native locks are held, before dispatch can reenter.
                const auto result = restoreCached(*target, *ui, *event);
                if (result != CloseAction::keepWatching) {
                    if (target == &container) {
                        followerOpeningIdentity = 0;
                        followerTradeOwnsContext.store(false, std::memory_order_release);
                    }
                    if (target == &journal && journalTabHandoff) resetJournalTabs();
                    target->openedIdentity = 0;
                }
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
RE::RefHandle distanceTarget(const Target& target) noexcept;

bool currentFollower() noexcept {
    if (!followerContract) return false;
    const auto handle = *reinterpret_cast<const RE::RefHandle*>(image + containerHandle);
    if (!handle) return false;
    const auto ref = RE::TESObjectREFR::LookupByHandle(handle);
    if (!ref || ref.get() == RE::PlayerCharacter::GetSingleton() || ref->GetFormType() != RE::FormType::ActorCharacter)
        return false;
    // Use the same VR Actor word and bit as the native OpenInventory route.
    const auto* actor = reinterpret_cast<const unsigned char*>(ref.get());
    std::uint32_t flags{};
    std::memcpy(&flags, actor + 0xe0, sizeof(flags));
    return (flags & (1u << 26)) != 0;
}
template<Target& target>
bool ownsTarget() noexcept;
void describeOwner(char* text, std::size_t size, const void* address) noexcept;

// Once per menu: a show message that did not come from the game's menu-open path (for example another
// plugin that hooked this menu after Souls and calls Souls from inside its own handler). Souls leaves
// that open paused; the log names who called.
void noteForeignCaller(Target& target, std::uintptr_t caller) noexcept {
    if (target.foreignCallerLogged.test_and_set()) return;
    char owner[320]{};
    describeOwner(owner, sizeof(owner), reinterpret_cast<const void*>(caller));
    char line[512]{};
    std::snprintf(line, sizeof(line),
                  "%s show came from %s, not the game's menu-open path; left paused (another plugin may have "
                  "hooked this menu after Souls)\n", target.name, owner);
    record(line);
}

template<class Value>
Value traceRead(const void* object, std::size_t offset) noexcept {
    Value value{};
    std::memcpy(&value, static_cast<const std::byte*>(object) + offset, sizeof(value));
    return value;
}

struct BookTrace {
    int mode;
    unsigned texture;
};

int servingThreadState() noexcept {
    const auto* state = *reinterpret_cast<void* const*>(image + 0x2feb130);
    return state ? traceRead<int>(state, 0x74) : -1;
}

BookTrace readBookTrace(const RE::IMenu* menu) noexcept {
    // These are the two operands of the native Book startup predicate.
    return {servingThreadState(), unsigned(traceRead<void*>(menu, 0x80) != nullptr)};
}

struct LockTrace {
    unsigned initialized;
    float pickAngle;
    float lockAngle;
};

bool onNativeMainThread(DWORD thread) noexcept {
    const auto* engine = *reinterpret_cast<void* const*>(image + 0x2feb7a0);
    return engine && thread && traceRead<DWORD>(engine, 0x20) == thread;
}

LockTrace readLockTrace(const void* menu) noexcept {
    // LockpickingMenu VR runtime data begins at +0x58.
    return {traceRead<unsigned char>(menu, 0x118), traceRead<float>(menu, 0xec), traceRead<float>(menu, 0xf0)};
}

template<Target& target>
RE::UI_MESSAGE_RESULTS traceMenuProcess(Process original, RE::IMenu* menu, RE::UIMessage& message,
                                       std::uintptr_t caller) {
    // The shared dispatcher keeps its menu reference through both Update arms.
    if ((caller != image + stockShowReturn && caller != image + stackedUpdateReturn &&
         caller != image + cachedUpdateReturn) ||
        !menu || traceRead<std::uintptr_t>(menu, 0) != image + target.vtable)
        return original(menu, message);
    const auto tick = GetTickCount64();
    const auto type = message.type.underlying();
    const bool sample = message.type == RE::UI_MESSAGE_TYPE::kShow
        ? target.traceShows.fetch_add(1, std::memory_order_relaxed) < 24
        : message.type == RE::UI_MESSAGE_TYPE::kUpdate && target.traceUpdates.take(tick, 250);
    if (!sample) return original(menu, message);

    const auto thread = GetCurrentThreadId();
    const auto flags = menu->menuFlags.underlying();
    char line[260]{};
    if constexpr (&target == &book) {
        const auto before = readBookTrace(menu);
        const auto result = original(menu, message);
        const auto outgoing = GetLastError();
        const auto after = readBookTrace(menu);
        std::snprintf(line, sizeof(line),
                      "Book trace tick=%llu tid=%lu message=%u result=%u flags=%x mode=%d->%d texture=%u->%u\n",
                      tick, thread, type, unsigned(result), flags, before.mode, after.mode, before.texture, after.texture);
        record(line);
        SetLastError(outgoing);
        return result;
    } else {
        const auto* engine = *reinterpret_cast<void* const*>(image + 0x2feb7a0);
        const auto initThread = engine ? traceRead<DWORD>(engine, 0x20) : 0;
        const auto before = readLockTrace(menu);
        const auto result = original(menu, message);
        const auto outgoing = GetLastError();
        const auto after = readLockTrace(menu);
        std::snprintf(line, sizeof(line),
                      "Lock trace tick=%llu tid=%lu initTid=%lu message=%u result=%u flags=%x "
                      "init=%u->%u pick=%+.3f->%+.3f lock=%+.3f->%+.3f\n",
                      tick, thread, initThread, type, unsigned(result), flags, before.initialized, after.initialized,
                      before.pickAngle, after.pickAngle, before.lockAngle, after.lockAngle);
        record(line);
        SetLastError(outgoing);
        return result;
    }
}

template<Target& target>
void releaseInitializedPause(RE::IMenu* menu, RE::UIMessage& message, RE::UI_MESSAGE_RESULTS result) noexcept;

template<Target& target>
__declspec(noinline) RE::UI_MESSAGE_RESULTS bridge(RE::IMenu* menu, RE::UIMessage& message) {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if constexpr (&target == &container || &target == &barter || &target == &gift) {
        // A valid tagged Hide is stripped by the shared dispatcher. If a later
        // hook bypasses it but still calls this slot, fail closed.
        if (message.data == &target.closeTag) {
            message.data = nullptr;
            return RE::UI_MESSAGE_RESULTS::kIgnore;
        }
    }
    const auto original = target.original.load(std::memory_order_acquire);
    const auto result = [&] {
        if constexpr (&target == &book || &target == &lockpicking)
            if (target.traceProcess.load(std::memory_order_relaxed))
                return traceMenuProcess<target>(original, menu, message, caller);
        return original(menu, message);
    }();
    if constexpr (&target == &book || &target == &lockpicking) {
        const bool deferred = &target == &book ? bookDeferredEnabled : lockDeferredEnabled;
        if (active.load(std::memory_order_acquire) && deferred && menu &&
            caller == image + stackedUpdateReturn && message.type == RE::UI_MESSAGE_TYPE::kUpdate) {
            const auto outgoing = GetLastError();
            releaseInitializedPause<target>(menu, message, result);
            SetLastError(outgoing);
        }
    }
    if (!active.load(std::memory_order_acquire) || caller != image + stockShowReturn || !menu) {
        if (active.load(std::memory_order_relaxed) && menu && caller != image + stockShowReturn &&
            message.type.underlying() == static_cast<std::uint32_t>(RE::UI_MESSAGE_TYPE::kShow)) {
            const DWORD outgoing = GetLastError();
            noteForeignCaller(target, caller);
            SetLastError(outgoing);
        }
        return result;
    }

    if constexpr (&target == &book || &target == &lockpicking)
        if (!target.installed) return result;  // An observation-only publication.
    const DWORD outgoing = GetLastError();
    const DWORD thread = GetCurrentThreadId();
    const auto* ui = lockedUi(thread);
    // Only the verified stock insertion owns the strong menu reference and both UI locks.
    const bool installed = ownsTarget<target>();
    if (installed && ui && ui == registeredUi && *reinterpret_cast<const std::uintptr_t*>(menu) == image + target.vtable) {
        const auto before = menu->menuFlags.underlying();
        const bool ownedOpen = target.openedIdentity != 0;
        const bool closeReady = ownsCloseCall();
        const bool menuOffStack = offStack(*ui, menu);
        const auto* messageName = message.menu.c_str();
        const bool nameMatches = std::strcmp(messageName, target.name) == 0;
        bool ready = !ownedOpen && closeReady && menuOffStack;
        // The stock pause keeps the native initialization path eligible. Do not
        // unpause an opening that still lacks the state that makes it usable.
        if constexpr (&target == &book || &target == &lockpicking) {
            if (ready && nameMatches && message.type == RE::UI_MESSAGE_TYPE::kShow) {
                const bool initialized = &target == &book ? readBookTrace(menu).texture != 0
                                                         : readLockTrace(menu).initialized != 0;
                if (!initialized && target.samples.load(std::memory_order_relaxed) < 12)
                    record(&target == &book ? "Book startup incomplete; stock pause retained\n"
                                           : "Lockpicking startup incomplete; stock pause retained\n");
                const bool pausedOpening = (before & (pauseBit | onStackBit | freezeBits)) == pauseBit &&
                    (result == RE::UI_MESSAGE_RESULTS::kHandled || result == RE::UI_MESSAGE_RESULTS::kPassOn);
                if constexpr (&target == &book) {
                    const bool measure = bookAdvanceTraceInstalled && bookTimingEnabled &&
                                         !initialized && bookTimingSamples < 12;
                    bookOpeningTrace = {};
                    if (pausedOpening && (bookDeferredEnabled || measure)) {
                        bookOpeningTrace = {reinterpret_cast<std::uintptr_t>(menu)};
                        bookOpeningTrace.logTiming = measure;
                        if (measure) ++bookTimingSamples;
                    }
                    // Even a previously allocated texture cannot substitute for
                    // completed page setup and normal native insertion.
                    ready = initialized && !configuredMenus.bookDeferredUnpause;
                } else {
                    lockOpeningIdentity = lockDeferredEnabled && pausedOpening
                        ? reinterpret_cast<std::uintptr_t>(menu) : 0;
                    lockUpdateOpening.store(lockFrameHandoff ? lockOpeningIdentity : 0, std::memory_order_release);
                    ready = false;
                }
            }
        }
        bool followerOpening = false;
        if constexpr (&target == &container) {
            // The validated native mode word is owned by this Show path.
            if (ready && nameMatches && message.type == RE::UI_MESSAGE_TYPE::kShow) {
                const auto mode = *reinterpret_cast<const std::uint32_t*>(image + containerMode);
                followerOpening = mode == 3 && configuredMenus.followerGear &&
                    target.original.load(std::memory_order_acquire) == reinterpret_cast<Process>(image + containerProcess) &&
                    currentFollower();
                ready = containerUnpauses(mode, configuredMenus, followerOpening);
                if (mode == 3 && configuredMenus.followerGear && target.samples.load(std::memory_order_relaxed) < 12)
                    record(followerOpening ? "NPC gear exchange: native teammate verified\n"
                                           : "NPC gear exchange: follower contract refused\n");
            }
        }
        auto after = before;
        const auto action = &target == &journal
            ? applyJournalProbe(after, message.type.underlying(), static_cast<unsigned>(result),
                                ready, nameMatches, true, ui->numPausesGame, journalTabHandoff)
            : applyShow(after, message.type.underlying(), static_cast<unsigned>(result), ready, nameMatches, true);
        if (action == Decision::changed) {
            target.openedIdentity = reinterpret_cast<std::uintptr_t>(menu);
            if constexpr (&target == &container)
                followerOpeningIdentity = followerOpening ? target.openedIdentity : 0;
            if constexpr (&target == &container || &target == &barter || &target == &gift) {
                if (target.advanceInstalled) {
                    target.distanceClose.begin();
                    target.nextDistanceSample = 0;
                    target.handle = followerOpening ? 0 : distanceTarget(target);
                }
            }
            menu->menuFlags.reset(RE::IMenu::Flag::kPausesGame);
            if constexpr (&target == &journal) {
                if (journalTabHandoff) resetJournalTabs(target.openedIdentity);
                menu->menuFlags.reset(RE::IMenu::Flag::kFreezeFrameBackground);
            }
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

template<Target& target>
bool ownsTarget() noexcept {
    if constexpr (&target == &selector || &target == &inventory) {
        if (paired) return ownsPair();
    }
    return target.installed && std::atomic_ref<Process>(slot(target)).load() == &bridge<target>;
}

template<class Function>
bool exchangePointer(Function& address, Function expected, Function next) noexcept {
    DWORD prior{};
    if (!VirtualProtect(&address, sizeof(address), PAGE_READWRITE, &prior)) return false;
    const bool exchanged = std::atomic_ref<Function>(address).compare_exchange_strong(expected, next);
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

bool exchangeSlot(Target& target, Process expected, Process next) noexcept {
    return exchangePointer(slot(target), expected, next);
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

// Name the module that owns a handler address, for the log ("outside any module" usually means an
// SKSE trampoline, which another plugin's hook sits behind).
void describeOwner(char* text, std::size_t size, const void* address) noexcept {
    HMODULE owner{};
    std::array<wchar_t, 512> path{};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCWSTR>(address), &owner) &&
        GetModuleFileNameW(owner, path.data(), static_cast<DWORD>(path.size()))) {
        const wchar_t* name = path.data();
        for (const wchar_t* p = path.data(); *p; ++p)
            if (*p == L'\\' || *p == L'/') name = p + 1;
        char narrow[256]{};
        WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, sizeof(narrow) - 1, nullptr, nullptr);
        std::snprintf(text, size, "%s+0x%llx", narrow,
                      static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(address) -
                                                      reinterpret_cast<std::uintptr_t>(owner)));
    } else {
        std::snprintf(text, size, "0x%llx (outside any module, likely another plugin's trampoline)",
                      static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(address)));
    }
}

#ifdef SOULS_TEST_FOREIGN_HANDLER
// Test builds only: stands in for another plugin's hook on the Inventory slot.
RE::UI_MESSAGE_RESULTS testForeignHandler(RE::IMenu* menu, RE::UIMessage& message) {
    return reinterpret_cast<Process>(image + inventory.process)(menu, message);
}
#endif

// The handler Souls will forward to: the stock one, or (when chaining is allowed) whatever another
// plugin already installed in the slot. Returns nullptr when Souls should leave this menu alone.
Process chooseOriginal(Target& target, Process stock, bool chainForeign) noexcept {
    const auto current = std::atomic_ref<Process>(slot(target)).load();
    if (current == stock) return stock;
    char owner[320]{};
    describeOwner(owner, sizeof(owner), reinterpret_cast<const void*>(current));
    char line[448]{};
    std::snprintf(line, sizeof(line), "%s handler is already hooked by %s; %s\n", target.name, owner,
                  chainForeign ? "working alongside it (ChainForeignHandlers=1)"
                               : "leaving this menu stock (ChainForeignHandlers=0)");
    record(line);
    return chainForeign && current ? current : nullptr;
}

bool rangeMatches(std::uintptr_t address, const unsigned char* bytes, std::size_t size) noexcept;

template<class Event>
using JournalInput = bool (*)(RE::MenuEventHandler*, Event*);
template<class Event>
std::atomic<JournalInput<Event>> originalJournalInput{};
template<class Event>
std::atomic<unsigned> journalButtonSamples{};
std::atomic<bool> traceJournalInput{};

template<class Event>
bool __declspec(noinline) observeJournalInput(RE::MenuEventHandler* handler, Event* event) {
    const auto original = originalJournalInput<Event>.load(std::memory_order_acquire);
    const bool trace = traceJournalInput.load(std::memory_order_acquire);
    bool handoff{};
    if constexpr (std::is_same_v<Event, RE::InputEvent>) {
        const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
        handoff = caller == image + 0x8d56ac && active.load(std::memory_order_acquire) && journalTabHandoff;
    }
    if ((!trace && !handoff) || !event || event->GetEventType() != RE::INPUT_EVENT_TYPE::kButton)
        return original(handler, event);

    const auto jobs = servingThreadState();
    const auto result = original(handler, event);
    const auto outgoing = GetLastError();
    const auto* button = static_cast<const RE::ButtonEvent*>(event);
    bool posted{};
    if (handoff && !result && jobs == 1 && button->IsDown()) {
        const auto device = static_cast<unsigned>(button->GetDevice());
        const auto key = device >= 3 && device <= 8 ? journalTabKey(button->QUserEvent().c_str()) : 0;
        if (key) {
            // The RTTI locator for the VR Journal input subobject specifies +0x40.
            const auto identity = reinterpret_cast<std::uintptr_t>(handler) - 0x40;
            AcquireSRWLockExclusive(&journalTabsLock);
            posted = journalTabs.post(identity, key, GetTickCount64());
            ReleaseSRWLockExclusive(&journalTabsLock);
        }
    }
    if (!trace || journalButtonSamples<Event>.fetch_add(1, std::memory_order_relaxed) >= 64) {
        SetLastError(outgoing);
        return result;
    }
    char line[192]{};
    std::snprintf(line, sizeof(line),
                  "Journal input %s tid=%lu jobs=%d device=%u id=%u down=%u up=%u action=\"%.42s\" result=%u queued=%u\n",
                  std::is_same_v<Event, RE::InputEvent> ? "CanProcess" : "ProcessButton", GetCurrentThreadId(), jobs,
                  static_cast<unsigned>(button->GetDevice()), button->GetIDCode(), unsigned(button->IsDown()),
                  unsigned(button->IsUp()), button->QUserEvent().c_str(), unsigned(result), unsigned(posted));
    record(line);
    SetLastError(outgoing);
    return result;
}

bool installJournalInputHooks(bool trace) noexcept {
    // Journal shares the serving-thread predicate recorded by the Book contract.
    constexpr auto predicate = bookTraceRanges[1];
    if (!rangeMatches(image + predicate.rva, predicate.bytes.data(), predicate.bytes.size()) ||
        !rangeMatches(image + journalCanProcessCode.rva, journalCanProcessCode.bytes.data(),
                      journalCanProcessCode.bytes.size()) ||
        !rangeMatches(image + journalProcessButtonCode.rva, journalProcessButtonCode.bytes.data(),
                      journalProcessButtonCode.bytes.size()))
        return false;

    using Admit = JournalInput<RE::InputEvent>;
    using Button = JournalInput<RE::ButtonEvent>;
    auto& admitSlot = *reinterpret_cast<Admit*>(image + journalCanProcessSlot);
    auto& buttonSlot = *reinterpret_cast<Button*>(image + journalProcessButtonSlot);
    const auto admit = reinterpret_cast<Admit>(image + journalCanProcessCode.rva);
    const auto button = reinterpret_cast<Button>(image + journalProcessButtonCode.rva);
    if (std::atomic_ref<Admit>(admitSlot).load() != admit || std::atomic_ref<Button>(buttonSlot).load() != button)
        return false;

    originalJournalInput<RE::InputEvent>.store(admit, std::memory_order_release);
    originalJournalInput<RE::ButtonEvent>.store(button, std::memory_order_release);
    if (!exchangePointer(admitSlot, admit, &observeJournalInput<RE::InputEvent>) ||
        !exchangePointer(buttonSlot, button, &observeJournalInput<RE::ButtonEvent>)) {
        // A raced or unrecoverable slot remains a forwarding-only wrapper.
        if (std::atomic_ref<Button>(buttonSlot).load() == &observeJournalInput<RE::ButtonEvent>)
            exchangePointer(buttonSlot, &observeJournalInput<RE::ButtonEvent>, button);
        if (std::atomic_ref<Admit>(admitSlot).load() == &observeJournalInput<RE::InputEvent>)
            exchangePointer(admitSlot, &observeJournalInput<RE::InputEvent>, admit);
        return false;
    }
    traceJournalInput.store(trace, std::memory_order_release);
    return true;
}

template<class Function>
bool publishTrace(std::uintptr_t slotRva, Range code, Function observer) noexcept {
    if (!rangeMatches(image + code.rva, code.bytes.data(), code.bytes.size())) {
        char line[96]{};
        std::snprintf(line, sizeof(line), "Input handler bytes differ at RVA 0x%llx\n",
                      static_cast<unsigned long long>(code.rva));
        record(line);
        return false;
    }
    auto& slot = *reinterpret_cast<Function*>(image + slotRva);
    const auto original = reinterpret_cast<Function>(image + code.rva);
    if (exchangePointer(slot, original, observer)) return true;
    char line[96]{};
    std::snprintf(line, sizeof(line), "Input slot could not be published at RVA 0x%llx\n",
                  static_cast<unsigned long long>(slotRva));
    record(line);
    return false;
}

TraceCadence lockInputSamples{};
using LockInput = bool (*)(RE::MenuEventHandler*, RE::ThumbstickEvent*);

bool observeLockInput(RE::MenuEventHandler* handler, RE::ThumbstickEvent* event) {
    const auto original = reinterpret_cast<LockInput>(image + lockpickingThumbstickCode.rva);
    const auto tick = GetTickCount64();
    if (!event || !lockInputSamples.take(tick, 125)) return original(handler, event);

    const auto* menu = reinterpret_cast<const std::byte*>(handler) - 0x40;
    if (traceRead<std::uintptr_t>(menu, 0) != image + lockpickingVtable) return original(handler, event);
    const auto before = readLockTrace(menu);
    const auto device = static_cast<unsigned>(event->GetDevice());
    const auto id = event->GetIDCode();
    const auto x = event->xValue;
    const auto y = event->yValue;
    const auto result = original(handler, event);
    const auto outgoing = GetLastError();
    char line[184]{};
    std::snprintf(line, sizeof(line),
                  "Lock stick tick=%llu device=%u id=%u x=%+.3f y=%+.3f used=%u pick=%+.3f lock=%+.3f\n",
                  tick, device, id, x, y, unsigned(result), before.pickAngle, before.lockAngle);
    record(line);
    SetLastError(outgoing);
    return result;
}

std::atomic<bool> controllerPriorityInstalled{};
std::atomic<std::uint64_t> controllerFocus{};

class StickTraceMenus final : public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
public:
    RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* event, EventSource* source) override {
        if (event) {
            const auto* name = event->menuName.c_str();
            unsigned bit{};
            if (event->opening && !std::strcmp(name, book.name) &&
                active.load(std::memory_order_acquire) && bookAdvanceTraceInstalled)
                markBookPauseStart(source);
            if (!std::strcmp(name, journal.name)) bit = 1;
            if (!std::strcmp(name, inventory.name)) bit = 2;
            if (!std::strcmp(name, container.name)) bit = 4;
            if (bit && event->opening) open.fetch_or(bit, std::memory_order_relaxed);
            if (bit && !event->opening) open.fetch_and(~bit, std::memory_order_relaxed);
            if (followerRoutingEnabled && (bit == 4 || !std::strcmp(name, "Dialogue Menu") ||
                followerInputState.load(std::memory_order_relaxed) != FollowerInputState::closed))
                refreshFollowerRouting(*event, source);
        }
        refreshControllerInput(event ? source : nullptr);
        return RE::BSEventNotifyControl::kContinue;
    }

    void refreshControllerInput(EventSource* source) noexcept {
        if (!controllerPriorityInstalled.load(std::memory_order_acquire) ||
            !active.load(std::memory_order_acquire) || source != static_cast<EventSource*>(registeredUi)) return;
        const auto* ui = lockedUi(GetCurrentThreadId());
        if (ui && ui == registeredUi)
            controllerFocus.store(updateMenuFocus(controllerFocus.load(std::memory_order_relaxed),
                                                 focusedMenu(*ui, true) != nullptr), std::memory_order_release);
        else if (focusSkips.fetch_add(1, std::memory_order_relaxed) < 4)
            record("Menu focus refresh skipped: UI locks not held on this thread\n");
    }
    std::atomic<unsigned> focusSkips{};

    std::atomic<unsigned> open{};
    std::atomic<bool> trace{};

private:
    static unsigned installedInputContext() noexcept {
        constexpr unsigned unavailable = ~0u;
        if (!followerContextVerified) return unavailable;
        // Stock menu insertion uses this ControlMap singleton. Its native
        // push reads the bounded priority stack pointer and size at 0x120/0x130.
        const auto* controlMap = *reinterpret_cast<const std::byte* const*>(image + 0x2f8aaa0);
        if (!controlMap) return unavailable;
        struct ContextStack {
            const unsigned* entries;
            std::uint64_t capacityAndPadding;
            unsigned size;
        } stack{};
        if (!ReadProcessMemory(GetCurrentProcess(), controlMap + 0x120, &stack, sizeof(stack), nullptr) ||
            !stack.entries || !stack.size || stack.size > 10) return unavailable;
        std::array<unsigned, 10> contexts{};
        if (!ReadProcessMemory(GetCurrentProcess(), stack.entries, contexts.data(),
                               stack.size * sizeof(unsigned), nullptr)) return unavailable;
        return contexts[stack.size - 1];
    }

    static void refreshFollowerRouting(const RE::MenuOpenCloseEvent& event, EventSource* source) noexcept {
        if (source != static_cast<EventSource*>(registeredUi) || !active.load(std::memory_order_acquire)) return;
        const auto* ui = lockedUi(GetCurrentThreadId());
        if (!ui || ui != registeredUi) return;
        const RE::IMenu* trade{};
        const RE::IMenu* dialogue{};
        for (const auto& entry : ui->menuMap) {
            const auto* menu = entry.second.menu.get();
            if (!menu || !menu->menuFlags.all(RE::IMenu::Flag::kOnStack)) continue;
            if (reinterpret_cast<std::uintptr_t>(menu) == followerOpeningIdentity) trade = menu;
            else if (!std::strcmp(entry.first.c_str(), "Dialogue Menu")) dialogue = menu;
        }
        const auto state = !trade ? FollowerInputState::closed :
                          dialogue ? FollowerInputState::dialogueAndTrade : FollowerInputState::trade;
        const auto outgoing = GetLastError();
        const auto context = trade ? installedInputContext() : ~0u;
        const auto itemContext = static_cast<unsigned>(RE::UserEvents::INPUT_CONTEXT_ID::kItemMenu);
        followerTradeOwnsContext.store(state == FollowerInputState::dialogueAndTrade &&
                                       !ui->numPausesGame && trade->inputContext.underlying() == itemContext &&
                                       context == itemContext, std::memory_order_release);
        if (followerInputState.exchange(state, std::memory_order_acq_rel) == state || !followerInputDiagnostics) {
            SetLastError(outgoing);
            return;
        }
        static unsigned transitions{};
        if (transitions >= 16) {
            SetLastError(outgoing);
            return;
        }
        ++transitions;
        char line[192]{};
        std::snprintf(line, sizeof(line),
                      "Follower input state=%u event=%s opening=%u pauses=%u trade_context=%u dialogue_context=%u stack_top=%u\n",
                      unsigned(state), event.menuName.c_str(), unsigned(event.opening), ui->numPausesGame,
                      trade ? trade->inputContext.underlying() : ~0u,
                      dialogue ? dialogue->inputContext.underlying() : ~0u, context);
        record(line);
        SetLastError(outgoing);
    }

    static void markBookPauseStart(EventSource* source) noexcept {
        if (source != static_cast<EventSource*>(registeredUi)) return;
        const auto* ui = lockedUi(GetCurrentThreadId());
        if (!ui || ui != registeredUi || !ui->numPausesGame || !bookOpeningTrace.identity ||
            bookOpeningTrace.shown != BookClock::time_point{}) return;
        // Native Open is emitted after stacking the menu and incrementing the pause count.
        for (const auto& entry : ui->menuStack) {
            const auto* menu = entry.get();
            if (menu && reinterpret_cast<std::uintptr_t>(menu) == bookOpeningTrace.identity &&
                menu->menuFlags.all(RE::IMenu::Flag::kOnStack, RE::IMenu::Flag::kPausesGame)) {
                bookOpeningTrace.shown = BookClock::now();
                break;
            }
        }
    }

public:
    static const RE::IMenu* focusedMenu(const RE::UI& ui, bool requireOwnedOrPaused = false) noexcept {
        // The verified stock insertion orders the stack by depth, with the
        // winning menu at the back. HUD-style overlays can leave context alone.
        for (auto index = ui.menuStack.size(); index;) {
            const auto* menu = ui.menuStack[--index].get();
            if (!menu || !menu->menuFlags.all(RE::IMenu::Flag::kOnStack)) continue;
            const auto identity = reinterpret_cast<std::uintptr_t>(menu);
            if (std::any_of(targets.begin(), targets.end(), [identity](const Target* target) {
                    return target->openedIdentity == identity;
                }))
                return menu;
            if (menu->UsesMenuContext() &&
                (!requireOwnedOrPaused || menu->menuFlags.all(RE::IMenu::Flag::kPausesGame))) return menu;
        }
        return nullptr;
    }
};

StickTraceMenus stickTraceMenus;
using PlayerStick = void (*)(RE::PlayerInputHandler*, RE::ThumbstickEvent*, RE::PlayerControlsData*);
template<bool Jump>
TraceCadence playerStickSamples{};
template<bool Jump>
void observePlayerStick(RE::PlayerInputHandler* handler, RE::ThumbstickEvent* event, RE::PlayerControlsData* data) {
    constexpr auto code = Jump ? jumpThumbstickCode : sneakThumbstickCode;
    const auto original = reinterpret_cast<PlayerStick>(image + code.rva);
    const auto incoming = GetLastError();
    const auto menus = stickTraceMenus.open.load(std::memory_order_relaxed);
    const auto tick = GetTickCount64();
    if (!stickTraceMenus.trace.load(std::memory_order_relaxed) ||
        !menus || !event || !playerStickSamples<Jump>.take(tick, 125)) {
        SetLastError(incoming);
        return original(handler, event, data);
    }
    const auto before = traceRead<unsigned char>(handler, 0x11);
    SetLastError(incoming);
    original(handler, event, data);
    const auto outgoing = GetLastError();
    const auto after = traceRead<unsigned char>(handler, 0x11);
    char line[160]{};
    std::snprintf(line, sizeof(line), "%s stick tick=%llu menus=%u device=%u x=%+.3f y=%+.3f latch=%u->%u blocked=0\n",
                  Jump ? "Jump" : "Sneak", tick, menus, static_cast<unsigned>(event->GetDevice()),
                  event->xValue, event->yValue, unsigned(before), unsigned(after));
    record(line);
    SetLastError(outgoing);
}

using InputEvent = RE::InputEvent;
using PlayerInputDispatch = void (*)(void*, InputEvent*);
using ClearInputQueue = void (*)(void*);
std::atomic<ClearInputQueue> originalInputQueueClear{};

// Native input polls can move between Skyrim job workers. The physical
// controls survive a poll, while closing-input ownership belongs to that poll.
SRWLOCK controllerResumeLock = SRWLOCK_INIT;
ControllerResume controllerResume{};
std::atomic<bool> controllerResumePending{};
std::atomic<std::uint64_t> releasedFocusGeneration{};
constinit thread_local bool menuOwnedInputPoll{};

void clearControllerInputQueue(void* queue) {
    if (reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == image + inputQueueClearReturn)
        menuOwnedInputPoll = false;
    originalInputQueueClear.load(std::memory_order_acquire)(queue);
}

bool controllerDevice(unsigned device) noexcept {
    return device >= ControllerResume::firstDevice && device <= ControllerResume::lastDevice;
}

bool controllerInputAllowed(ControllerResume& resume, const InputEvent& event, unsigned device, bool focused) noexcept {
    using Type = RE::INPUT_EVENT_TYPE;
    switch (event.GetEventType()) {
    case Type::kButton: {
        if (!focused && !resume.buttonCount) return true;
        // The VR button extends IDEvent with its wand field before the values.
        const auto button = traceRead<std::uint32_t>(&event, 0x20);
        const auto value = traceRead<float>(&event, 0x30);
        const auto held = traceRead<float>(&event, 0x34);
        return resume.button(focused, device, button, value > 0, held == 0);
    }
    case Type::kThumbstick: {
        const auto& stick = static_cast<const RE::ThumbstickEvent&>(event);
        const auto id = stick.GetIDCode();
        if (id != RE::ThumbstickEvent::InputTypes::kLeftThumbstick &&
            id != RE::ThumbstickEvent::InputTypes::kRightThumbstick) return !focused;
        const auto axis = (device - ControllerResume::firstDevice) * 2 +
                          (id - RE::ThumbstickEvent::InputTypes::kLeftThumbstick);
        if (!focused && !resume.heldAxes[axis]) return true;
        const bool neutral = std::abs(stick.xValue) < 0.15f && std::abs(stick.yValue) < 0.15f;
        return resume.stick(focused, axis, neutral);
    }
    case Type::kVrTouchpadPosition:
    case Type::kVrTouchpadSwipe:
        return !focused;
    case Type::kDeviceConnect:
        resume.disconnected(device);
        return true;
    default:
        return !focused;
    }
}

bool allowControllerInput(const InputEvent& event, bool focused) noexcept {
    const auto device = static_cast<unsigned>(event.GetDevice());
    if (!controllerDevice(device) || (!focused && !controllerResumePending.load(std::memory_order_acquire))) return true;

    // Only state updates are synchronized. Skyrim and other plugins receive
    // their callbacks outside this lock.
    AcquireSRWLockExclusive(&controllerResumeLock);
    const bool allowed = controllerInputAllowed(controllerResume, event, device, focused);
    controllerResumePending.store(controllerResume.pending(), std::memory_order_release);
    ReleaseSRWLockExclusive(&controllerResumeLock);
    return allowed;
}

bool priorityActive() noexcept {
    return controllerPriorityInstalled.load(std::memory_order_acquire) && active.load(std::memory_order_acquire);
}

using MenuInput = RE::BSEventNotifyControl (*)(void*, InputEvent* const*, RE::BSTEventSource<InputEvent*>*);
std::atomic<MenuInput> originalMenuInput{};
const MenuInput* dialogueContinuation{};
constexpr std::uintptr_t menuInputSlot = 0x173c550;
constexpr std::uintptr_t menuInputNative = 0x8d3bf0;

bool controllerOnlyBatch(const InputEvent* event) noexcept {
    unsigned remaining = 64;
    if (!event) return false;
    for (; event && remaining; event = event->next, --remaining)
        if (!controllerDevice(static_cast<unsigned>(event->GetDevice()))) return false;
    return !event;
}

bool followerRouteApplies(InputEvent* const* events, std::uint64_t focus) noexcept {
    if (!dialogueTradeInstalled || !hasMenuFocus(focus) ||
        !followerTradeOwnsContext.load(std::memory_order_acquire)) return false;
    return *dialogueContinuation == reinterpret_cast<MenuInput>(image + menuInputNative) &&
           events && controllerOnlyBatch(*events);
}

bool qualifyDialogueTradeRouting(MenuInput observed) noexcept {
    const auto module = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(L"DialogueMovementEnabler.dll"));
    if (!module || !rangeMatches(image + menuInputNative, traceCode8d3bf0, sizeof(traceCode8d3bf0))) return false;
    // The qualified wrapper only rewrites input before calling its saved MenuControls listener.
    const auto entry = reinterpret_cast<MenuInput>(module + 0x23230);
    if (observed != entry) return false;
    const auto* continuation = reinterpret_cast<const MenuInput*>(module + 0xd8330);
    const auto stock = reinterpret_cast<MenuInput>(image + menuInputNative);
    std::array<unsigned char, 0x1dc9> code{};
    MenuInput saved{};
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(entry), code.data(), code.size(), nullptr) ||
        !ReadProcessMemory(GetCurrentProcess(), continuation, &saved, sizeof(saved), nullptr) || saved != stock)
        return false;
    std::uint64_t fingerprint = 14695981039346656037ull;
    for (const auto byte : code) fingerprint = (fingerprint ^ byte) * 1099511628211ull;
    if (fingerprint != 0xcd8ead70f32bf20dull) return false;
    dialogueContinuation = continuation;
    return true;
}

struct FollowerInputSample {
    const InputEvent* event{};
    RE::INPUT_EVENT_TYPE type{};
    unsigned device{}, id{};
    char before[28]{};
};

using FollowerInputSamples = std::array<FollowerInputSample, 2>;

FollowerInputSamples sampleFollowerInput(const InputEvent* head, FollowerInputState state,
                                         std::uint64_t now) noexcept {
    FollowerInputSamples samples{};
    static std::array<std::array<TraceCadence, 2>, 2> cadence{};
    unsigned remaining = 32;
    for (auto* event = head; event && remaining--; event = event->next) {
        const auto device = static_cast<unsigned>(event->GetDevice());
        const auto type = event->GetEventType();
        const bool button = type == RE::INPUT_EVENT_TYPE::kButton;
        if (!controllerDevice(device) || (!button && type != RE::INPUT_EVENT_TYPE::kThumbstick)) continue;
        auto& sample = samples[button ? 0 : 1];
        if (sample.event) continue;
        if (button) {
            if (!(traceRead<float>(event, 0x30) > 0) || traceRead<float>(event, 0x34) != 0) continue;
        } else {
            const auto* stick = static_cast<const RE::ThumbstickEvent*>(event);
            if (std::max(std::abs(stick->xValue), std::abs(stick->yValue)) < 0.3f) continue;
        }
        const auto* identity = event->AsIDEvent();
        if (!identity || !cadence[state == FollowerInputState::dialogueAndTrade][button].take(now, 300, 8)) continue;
        sample = {event, type, device, identity->GetIDCode(), {}};
        std::snprintf(sample.before, sizeof(sample.before), "%.27s", identity->userEvent.c_str());
    }
    return samples;
}

void recordFollowerInput(const FollowerInputSamples& samples, const InputEvent* head,
                         FollowerInputState state, bool menuOwnsInput) noexcept {
    for (const auto& sample : samples) {
        if (!sample.event) continue;
        const char* after = "<not retained>";
        unsigned remaining = 32;
        for (auto* event = head; event && remaining--; event = event->next) {
            if (event != sample.event || event->GetEventType() != sample.type ||
                static_cast<unsigned>(event->GetDevice()) != sample.device) continue;
            const auto* identity = event->AsIDEvent();
            if (identity && identity->GetIDCode() == sample.id) after = identity->userEvent.c_str();
            break;
        }
        char line[176]{};
        std::snprintf(line, sizeof(line), "Follower input state=%u focus=%u type=%u device=%u id=%u action=\"%.27s\"->\"%.27s\"\n",
                      unsigned(state), unsigned(menuOwnsInput), unsigned(sample.type), sample.device,
                      sample.id, sample.before, after);
        record(line);
    }
}

RE::BSEventNotifyControl deliverMenuInput(void* controls, InputEvent* const* events,
                                          RE::BSTEventSource<InputEvent*>* source, bool nativePoll) {
    const auto original = originalMenuInput.load(std::memory_order_acquire);
    if (!nativePoll || !priorityActive()) return original(controls, events, source);
    const auto entryFocus = controllerFocus.load(std::memory_order_acquire);
    const auto followerState = followerInputDiagnostics ? followerInputState.load(std::memory_order_acquire)
                                                        : FollowerInputState::closed;
    // The listener can close the menu before PlayerControls runs. Keep ownership
    // through the stock poll's queue reset, including when another listener stops delivery.
    menuOwnedInputPoll |= hasMenuFocus(entryFocus);
    FollowerInputSamples samples{};
    if (events && followerState != FollowerInputState::closed) {
        const auto incoming = GetLastError();
        samples = sampleFollowerInput(*events, followerState, GetTickCount64());
        SetLastError(incoming);
    }
    const auto route = followerRouteApplies(events, entryFocus)
        ? reinterpret_cast<MenuInput>(image + menuInputNative) : original;
    const auto result = route(controls, events, source);
    menuOwnedInputPoll |= menuOwnsBatch(entryFocus, controllerFocus.load(std::memory_order_acquire));
    if (events && followerState != FollowerInputState::closed) {
        const auto outgoing = GetLastError();
        recordFollowerInput(samples, *events, followerState, menuOwnedInputPoll);
        SetLastError(outgoing);
    }
    if (events && menuOwnedInputPoll) {
        // Even when stock PlayerControls declines input, remember what the menu held.
        unsigned remaining = 64;
        for (const auto* event = *events; event && remaining--; event = event->next)
            allowControllerInput(*event, true);
    }
    return result;
}

RE::BSEventNotifyControl menuControllerInput(void* controls, InputEvent* const* events,
                                             RE::BSTEventSource<InputEvent*>* source) {
    return deliverMenuInput(controls, events, source,
        reinterpret_cast<std::uintptr_t>(_ReturnAddress()) == image + inputListenerReturn);
}

void releaseControlsForFocus(void* controls, std::uint64_t focus) {
    const auto generation = focusGeneration(focus);
    if (!menuOwnedInputPoll || traceRead<unsigned char>(controls, 0xa0)) return;
    // PlayerControls is invoked under the native input event source's lock.
    // Claim the focus generation once across all workers before releasing.
    auto released = releasedFocusGeneration.load(std::memory_order_relaxed);
    do {
        if (generation <= released) return;
    } while (!releasedFocusGeneration.compare_exchange_weak(released, generation, std::memory_order_relaxed));
    // Use Skyrim's held-state mark and ForceRelease from its PlayerControls
    // input phase. No UI pause or synthetic menu event is needed.
    using ReleaseControls = void (*)(void*);
    const auto incoming = GetLastError();
    reinterpret_cast<ReleaseControls>(image + markHeldControls)(controls);
    reinterpret_cast<ReleaseControls>(image + releaseHeldControls)(controls);
    SetLastError(incoming);
}

bool admitPlayerInput(void* controls) {
    using Admission = bool (*)(void*);
    if (priorityActive()) {
        // Admission is reached even when this input batch contains no events.
        const auto focus = controllerFocus.load(std::memory_order_acquire);
        menuOwnedInputPoll |= hasMenuFocus(focus);
        if (menuOwnedInputPoll) releaseControlsForFocus(controls, focus);
    }
    return reinterpret_cast<Admission>(image + playerInputAdmission)(controls);
}

void dispatchPlayerInput(void* controls, InputEvent* event) {
    const auto original = reinterpret_cast<PlayerInputDispatch>(image + playerInputDispatch);
    if (!priorityActive() || !event) return original(controls, event);
    const auto focus = controllerFocus.load(std::memory_order_acquire);
    menuOwnedInputPoll |= hasMenuFocus(focus);
    if (menuOwnedInputPoll) releaseControlsForFocus(controls, focus);
    if (allowControllerInput(*event, menuOwnedInputPoll)) original(controls, event);
}

bool matchesTraceRanges(std::span<const Range> ranges, const char* refusal = nullptr) noexcept {
    for (const auto& range : ranges) {
        if (rangeMatches(image + range.rva, range.bytes.data(), range.bytes.size())) continue;
        if (refusal) {
            char line[172]{};
            std::snprintf(line, sizeof(line), "%s at RVA 0x%llx\n", refusal,
                          static_cast<unsigned long long>(range.rva));
            record(line);
        }
        return false;
    }
    return true;
}

using InputWord = std::array<unsigned char, 8>;

bool executableInputDestination(std::uintptr_t address) noexcept {
    MEMORY_BASIC_INFORMATION region{};
    if (!VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) ||
        region.State != MEM_COMMIT || region.Protect & PAGE_GUARD) return false;
    constexpr DWORD executable = PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    return (region.Protect & executable) != 0;
}

bool matchesExcept(Range range, std::uintptr_t field, std::size_t width) noexcept {
    if (field < range.rva) return false;
    const auto offset = field - range.rva;
    if (offset > range.bytes.size() || width > range.bytes.size() - offset) return false;
    return rangeMatches(image + range.rva, range.bytes.data(), offset) &&
           rangeMatches(image + field + width, range.bytes.data() + offset + width,
                        range.bytes.size() - offset - width);
}

std::uintptr_t readCallTarget(std::uintptr_t call) noexcept {
    std::int32_t displacement{};
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(call + 1),
                           &displacement, sizeof(displacement), nullptr)) return 0;
    return call + 5 + displacement;
}

std::uintptr_t moduleCallTarget(std::uintptr_t target, HMODULE module) noexcept {
    if (!module || !executableInputDestination(target)) return 0;
    HMODULE owner{};
    constexpr auto flags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
    if (GetModuleHandleExW(flags, reinterpret_cast<LPCWSTR>(target), &owner)) return owner == module ? target : 0;
    // Follow only the usual SKSE JMP [RIP] relay. The engine's already installed
    // call continues to own forwarding; this check does not execute the target.
    constexpr std::array<unsigned char, 6> indirectJump{0xff, 0x25, 0, 0, 0, 0};
    if (!rangeMatches(target, indirectJump.data(), indirectJump.size())) return 0;
    std::uintptr_t destination{};
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(target + indirectJump.size()),
                           &destination, sizeof(destination), nullptr) ||
        !executableInputDestination(destination) ||
        !GetModuleHandleExW(flags, reinterpret_cast<LPCWSTR>(destination), &owner) || owner != module) return 0;
    return destination;
}

bool matchesLockStartup(bool chainForeign) noexcept {
    if (matchesTraceRanges(lockpickingTraceRanges)) return true;
    constexpr std::uintptr_t call = 0x8c3f2c;
    if (!chainForeign || !matchesExcept(lockpickingTraceRanges[0], call + 1, 4) ||
        !moduleCallTarget(readCallTarget(image + call), GetModuleHandleW(L"EngineFixes.dll"))) return false;
    record("Lockpicking initialization preserved the Engine Fixes angle guard\n");
    return true;
}

bool matchesBookPresentation(bool chainForeign) noexcept {
    constexpr std::uintptr_t floatOffset = 0x882350;
    constexpr std::uintptr_t takeButtonCall = 0x8835ca;
    constexpr unsigned char observedFloatOffset = 0xb8;
    const bool updateMatches = matchesTraceRanges({bookPresentationRanges, 1}) ||
        (chainForeign && matchesExcept(bookPresentationRanges[0], floatOffset, 1) &&
         rangeMatches(image + floatOffset, &observedFloatOffset, 1));
    if (!updateMatches) {
        record("Book deferred release refused at the Update presentation bytes\n");
        return false;
    }
    if (matchesTraceRanges({bookPresentationRanges + 1, 1})) return true;
    if (!chainForeign || !matchesExcept(bookPresentationRanges[1], takeButtonCall + 1, 4) ||
        !moduleCallTarget(readCallTarget(image + takeButtonCall), GetModuleHandleW(L"po3_Tweaks.dll"))) {
        record("Book deferred release refused at the page setup or Take-button call bytes\n");
        return false;
    }
    record("Book deferred release preserved the Tweaks Take-button hook\n");
    return true;
}

bool checkControllerRanges(std::span<const Range> ranges, const char* name) noexcept {
    for (const auto& range : ranges) {
        if (rangeMatches(image + range.rva, range.bytes.data(), range.bytes.size())) continue;
        char line[128]{};
        std::snprintf(line, sizeof(line), "Controller priority refused: %s differs at RVA 0x%llx\n",
                      name, static_cast<unsigned long long>(range.rva));
        record(line);
        return false;
    }
    return true;
}

template<std::size_t N, class Fn>
bool prepareInputCall(InputWord& word, std::uintptr_t site, std::size_t callOffset,
                      const std::array<unsigned char, N>& prefix, Fn destination) {
    auto& trampoline = SKSE::GetTrampoline();
    using Relay = std::array<unsigned char, N + 14>;
    if (trampoline.free_size() < sizeof(Relay)) return false;
    auto* relay = trampoline.allocate<Relay>();
    const auto distance = reinterpret_cast<std::intptr_t>(relay) -
        static_cast<std::intptr_t>(site + callOffset + 5);
    if (distance < std::numeric_limits<std::int32_t>::min() ||
        distance > std::numeric_limits<std::int32_t>::max()) return false;
    std::copy(prefix.begin(), prefix.end(), relay->begin());
    const unsigned char jump[]{0xff, 0x25, 0, 0, 0, 0};
    std::memcpy(relay->data() + N, jump, sizeof(jump));
    const auto target = reinterpret_cast<std::uintptr_t>(destination);
    std::memcpy(relay->data() + N + sizeof(jump), &target, sizeof(target));
    if (!FlushInstructionCache(GetCurrentProcess(), relay, sizeof(Relay))) return false;
    const auto relative = static_cast<std::int32_t>(distance);
    word[callOffset] = 0xe8;
    std::memcpy(word.data() + callOffset + 1, &relative, sizeof(relative));
    return true;
}

bool installControllerPriority(bool chainForeign) noexcept {
    if (!checkControllerRanges(stickOwnershipRanges, "menu ownership") ||
        !checkControllerRanges(controllerFocusRanges, "input listeners") ||
        !rangeMatches(image + menuInputNative, traceCode8d3bf0, sizeof(traceCode8d3bf0))) return false;
    auto& menuSlot = *reinterpret_cast<MenuInput*>(image + menuInputSlot);
    const auto previousMenu = std::atomic_ref<MenuInput>(menuSlot).load();
    const auto stockMenu = reinterpret_cast<MenuInput>(image + menuInputNative);
    if (previousMenu != stockMenu && (!chainForeign ||
            !executableInputDestination(reinterpret_cast<std::uintptr_t>(previousMenu)))) {
        record("Controller priority refused: unrecognized MenuControls listener\n");
        return false;
    }
    try {
        const auto queueSite = image + inputQueueClear;
        const auto admissionSite = image + playerAdmissionWord;
        const auto playerSite = image + playerInputWord;
        auto& trampoline = SKSE::GetTrampoline();
        using ClearRelay = std::array<unsigned char, stockInputQueuePrefix.size() + 14>;
        if (trampoline.free_size() < sizeof(ClearRelay)) return false;
        auto* originalClear = trampoline.allocate<ClearRelay>();
        // These complete stock instructions touch only RAX and the queue. The
        // leaf continuation keeps the original arguments and return address.
        std::copy(stockInputQueuePrefix.begin(), stockInputQueuePrefix.end(), originalClear->begin());
        constexpr unsigned char jump[]{0xff, 0x25, 0, 0, 0, 0};
        const auto continuation = queueSite + stockInputQueuePrefix.size();
        std::memcpy(originalClear->data() + stockInputQueuePrefix.size(), jump, sizeof(jump));
        std::memcpy(originalClear->data() + stockInputQueuePrefix.size() + sizeof(jump),
                    &continuation, sizeof(continuation));
        if (!FlushInstructionCache(GetCurrentProcess(), originalClear, sizeof(ClearRelay))) return false;

        InputWord stockQueue{};
        std::copy_n(stockInputQueuePrefix.begin(), stockQueue.size(), stockQueue.begin());
        auto queue = stockQueue;
        auto admission = stockPlayerAdmissionWord;
        auto player = stockPlayerInputWord;
        // Relocate the two MOVs and skip the old operand to native +0x0b.
        player[5] = 0xeb;
        player[6] = 4;
        constexpr std::array<unsigned char, 6> playerArguments{0x48, 0x8b, 0xd3, 0x48, 0x8b, 0xcf};
        constexpr std::array<unsigned char, 0> unchangedArguments{};
        if (!prepareInputCall(queue, queueSite, 0, unchangedArguments, &clearControllerInputQueue) ||
            !prepareInputCall(admission, admissionSite, 0, unchangedArguments, &admitPlayerInput) ||
            !prepareInputCall(player, playerSite, 0, playerArguments, &dispatchPlayerInput)) return false;
        queue[0] = 0xe9; // Tail into the wrapper with the poll's original return address.
        originalInputQueueClear.store(reinterpret_cast<ClearInputQueue>(originalClear), std::memory_order_release);
        originalMenuInput.store(previousMenu, std::memory_order_release);
        struct Patch {
            std::uintptr_t site;
            std::uint64_t stock, replacement;
        };
        const Patch patches[]{
            {queueSite, std::bit_cast<std::uint64_t>(stockQueue), std::bit_cast<std::uint64_t>(queue)},
            {admissionSite, std::bit_cast<std::uint64_t>(stockPlayerAdmissionWord), std::bit_cast<std::uint64_t>(admission)},
            {playerSite, std::bit_cast<std::uint64_t>(stockPlayerInputWord), std::bit_cast<std::uint64_t>(player)}
        };
        std::size_t applied{};
        for (; applied < std::size(patches); ++applied) {
            const auto& patch = patches[applied];
            if (!exchangeCloseCall(reinterpret_cast<void*>(patch.site), patch.stock, patch.replacement)) break;
        }
        if (applied == std::size(patches) && exchangePointer(menuSlot, previousMenu, &menuControllerInput)) {
            record("Controller priority installed at native listeners and queue reset\n");
            return true;
        }
        while (applied) {
            const auto& patch = patches[--applied];
            exchangeCloseCall(reinterpret_cast<void*>(patch.site), patch.replacement, patch.stock);
        }
        record("Controller priority refused: input listener publication failed\n");
    } catch (...) {
        record("Controller priority refused: input relay preparation threw\n");
    }
    return false;
}

bool bindOriginal(Target& target, bool chainForeign) noexcept {
    const auto address = image + target.process;
    if (!rangeMatches(address, target.entry.data(), target.entry.size())) {
        char line[128]{};
        std::snprintf(line, sizeof(line), "%s handler bytes differ; menu stays stock\n", target.name);
        record(line);
        return false;
    }
    const auto original = chooseOriginal(target, reinterpret_cast<Process>(address), chainForeign);
    if (!original) return false;
    target.original.store(original, std::memory_order_release);
    return true;
}

template<Target& target>
bool publishIndividual(bool chainForeign) noexcept {
    target.installed = bindOriginal(target, chainForeign) &&
        exchangeSlot(target, target.original.load(), &bridge<target>);
    return target.installed;
}


template<Target& target>
void installProcessTrace(bool unpause, bool nativeMatches, bool chainForeign) noexcept {
    const bool enabled = nativeMatches && matchesTraceRanges(traceDispatchRanges) &&
        (unpause || (bindOriginal(target, chainForeign) && exchangeSlot(target, target.original.load(), &bridge<target>)));
    target.traceProcess.store(enabled, std::memory_order_relaxed);
    char line[112]{};
    std::snprintf(line, sizeof(line), "%s ProcessMessage trace %s\n", target.name,
                  !enabled ? "refused" : unpause ? "armed for verified unpause" : "installed with stock flags");
    record(line);
}

using Advance = void (*)(RE::IMenu*, float, std::uint32_t);

Advance& advanceSlot(Target& target) noexcept {
    return *reinterpret_cast<Advance*>(image + target.vtable + 0x28);
}

RE::RefHandle distanceTarget(const Target& target) noexcept {
    auto read = [](std::uintptr_t rva) { return *reinterpret_cast<const RE::RefHandle*>(image + rva); };
    if (&target == &container) return read(containerHandle);
    if (&target == &barter) return read(barterHandle);
    const auto player = RE::PlayerCharacter::GetSingleton();
    if (!player) return 0;
    const auto gifter = read(giftGifter), receiver = read(giftReceiver);
    if (!gifter || !receiver || gifter == receiver) return 0;
    auto from = RE::TESObjectREFR::LookupByHandle(gifter);
    auto to = RE::TESObjectREFR::LookupByHandle(receiver);
    if (!from || !to) return 0;
    if (from.get() == player && to.get() != player) return receiver;
    if (to.get() == player && from.get() != player) return gifter;
    return 0;
}

double targetDistance(const Target& target) noexcept {
    if (!target.handle || distanceTarget(target) != target.handle) return -1;
    const auto* player = RE::PlayerCharacter::GetSingleton();
    const auto ref = RE::TESObjectREFR::LookupByHandle(target.handle);
    if (!player || !ref || ref.get() == player || ref->IsDisabled()) return -1;
    const auto* cell = player->GetParentCell();
    const auto* targetCell = ref->GetParentCell();
    if (!cell || !targetCell) return -1;
    if (cell != targetCell) {
        const auto* world = player->GetWorldspace();
        if (!world || world != ref->GetWorldspace()) return -1;
    }
    const auto pos = player->GetPosition(), other = ref->GetPosition();
    return std::hypot(static_cast<double>(pos.x) - other.x,
                      static_cast<double>(pos.y) - other.y,
                      static_cast<double>(pos.z) - other.z);
}

double distanceLimit() noexcept {
    return static_cast<double>(configuredMenus.autoCloseDistance) * unitsPerMeter;
}

bool ownsHideCall() noexcept {
    const auto bytes = std::bit_cast<std::array<unsigned char, 8>>(hidePatch);
    return hidePatch && rangeMatches(image + hideWord, bytes.data(), bytes.size());
}

bool ownsProcess(Target& target) noexcept {
    const auto current = std::atomic_ref<Process>(slot(target)).load();
    if (&target == &container) return current == &bridge<container>;
    if (&target == &barter) return current == &bridge<barter>;
    return current == &bridge<gift>;
}

bool currentDistanceMenu(const Target& target, const RE::UI& ui, const RE::IMenu* menu) noexcept {
    return menu && target.openedIdentity == reinterpret_cast<std::uintptr_t>(menu) &&
        !offStack(ui, menu) && ui.numPausesGame == 0 &&
        *reinterpret_cast<const std::uintptr_t*>(menu) == image + target.vtable &&
        menu->menuFlags.all(RE::IMenu::Flag::kOnStack) &&
        !menu->menuFlags.all(RE::IMenu::Flag::kPausesGame);
}

RE::UI_MESSAGE_RESULTS dispatchHide(RE::IMenu* menu, RE::UIMessage& message) {
    const auto incoming = GetLastError();
    for (auto* target : distanceMenus) {
        if (message.data != &target->closeTag) continue;
        // Strip our payload before the original or any foreign handler sees it.
        // A consumed message is never allowed to carry this tag back into the queue.
        message.data = nullptr;
        const auto* ui = lockedUi(GetCurrentThreadId());
        if (!ui || ui != registeredUi) {
            SetLastError(incoming);
            return RE::UI_MESSAGE_RESULTS::kIgnore;
        }
        const bool current = target->distanceClose.pending == target->distanceClose.opening &&
            target->distanceClose.pending != 0 && active.load(std::memory_order_acquire) && ownsCloseCall() &&
            message.type == RE::UI_MESSAGE_TYPE::kHide &&
            std::strcmp(message.menu.c_str(), target->name) == 0 &&
            currentDistanceMenu(*target, *ui, menu) && ownsProcess(*target);
        const auto distance = current ? targetDistance(*target) : -1;
        if (!target->distanceClose.consume(current, distance, distanceLimit())) {
            SetLastError(incoming);
            return RE::UI_MESSAGE_RESULTS::kIgnore;
        }
        record("Accepted distance auto-close for matching menu opening\n");
        break;
    }
    const auto handler = (*reinterpret_cast<Process* const*>(menu))[4];
    SetLastError(incoming);
    return handler(menu, message);
}

using HideRelay = std::array<unsigned char, 78>;

HideRelay makeHideRelay() noexcept {
    HideRelay relay{
        0x48, 0x8b, 0xcf,                   // mov rcx,rdi
        0x48, 0x8b, 0x42, 0x10,             // mov rax,[rdx+10h] (message data)
        0x48, 0x3b, 0x05, 0x20, 0, 0, 0, 0x74, 0x18, // compare container tag, je tagged
        0x48, 0x3b, 0x05, 0x1f, 0, 0, 0, 0x74, 0x0f, // compare barter tag, je tagged
        0x48, 0x3b, 0x05, 0x1e, 0, 0, 0, 0x74, 0x06, // compare gift tag, je tagged
        0x48, 0x8b, 0x01, 0xff, 0x60, 0x20, // ordinary: mov rax,[rcx]; jmp [rax+20h]
        0xff, 0x25, 0x18, 0, 0, 0           // tagged: jmp [rip+18h]
    };
    const std::array<std::uintptr_t, 4> addresses{
        reinterpret_cast<std::uintptr_t>(&container.closeTag),
        reinterpret_cast<std::uintptr_t>(&barter.closeTag),
        reinterpret_cast<std::uintptr_t>(&gift.closeTag),
        reinterpret_cast<std::uintptr_t>(&dispatchHide)
    };
    std::memcpy(relay.data() + 46, addresses.data(), sizeof(addresses));
    return relay;
}

bool prepareHideCall() {
    auto& trampoline = SKSE::GetTrampoline();
    if (trampoline.free_size() < sizeof(HideRelay)) return false;
    auto* relay = trampoline.allocate<HideRelay>();
    const auto displacement = reinterpret_cast<std::intptr_t>(relay) -
        static_cast<std::intptr_t>(image + hideCall + 5);
    if (displacement < std::numeric_limits<std::int32_t>::min() ||
        displacement > std::numeric_limits<std::int32_t>::max()) return false;
    *relay = makeHideRelay();
    if (!FlushInstructionCache(GetCurrentProcess(), relay, sizeof(HideRelay))) return false;
    constexpr std::array<unsigned char, 8> stock{0xd5,0x48,0x8b,0xcf,0xff,0x50,0x20,0x83};
    auto patch = stock;
    // NOP then CALL preserves the native return instruction at F1AA57.
    patch[1] = 0x90;
    patch[2] = 0xe8;
    const auto relative = static_cast<std::int32_t>(displacement);
    std::memcpy(patch.data() + 3, &relative, sizeof(relative));
    hidePatch = std::bit_cast<std::uint64_t>(patch);
    return exchangeCloseCall(reinterpret_cast<void*>(image + hideWord),
                             std::bit_cast<std::uint64_t>(stock), hidePatch);
}

const RE::UI* idleMovieUi(DWORD thread) noexcept {
    // Message processing owns the outer CS from before its first pop. Exclude
    // it here so an empty queue cannot hide a popped but unconsumed tag.
    const auto* cs = reinterpret_cast<const volatile CRITICAL_SECTION*>(image + 0x318B978);
    if (cs->OwningThread || cs->RecursionCount) return nullptr;
    const auto ui = *reinterpret_cast<const volatile std::uintptr_t*>(image + 0x1F83200);
    if (!ui) return nullptr;
    const auto* lock = reinterpret_cast<const volatile std::uint32_t*>(ui + 0x158);
    return lock[0] == thread && lock[1] == 1 ? reinterpret_cast<const RE::UI*>(ui) : nullptr;
}

bool queueEmpty(RE::UIMessageQueue& queue) noexcept;
bool recognizedQueue(const RE::UIMessageQueue& queue) noexcept;

bool currentPausedOpening(const RE::UI& ui, const RE::IMenu* menu, const Target& target,
                          std::uintptr_t identity) noexcept {
    return ui.numPausesGame == 1 && identity == reinterpret_cast<std::uintptr_t>(menu) &&
           !target.openedIdentity && traceRead<std::uintptr_t>(menu, 0) == image + target.vtable &&
           menu->menuFlags.all(RE::IMenu::Flag::kOnStack, RE::IMenu::Flag::kPausesGame) && !offStack(ui, menu);
}

template<Target& target>
void releaseInitializedPause(RE::IMenu* menu, RE::UIMessage& message, RE::UI_MESSAGE_RESULTS result) noexcept {
    if (message.data || !ownsCloseCall() || !ownsTarget<target>()) return;
    const auto thread = GetCurrentThreadId();
    const auto* ui = lockedUi(thread);
    if (!ui || ui != registeredUi) return;
    const auto identity = &target == &book ? bookOpeningTrace.identity : lockOpeningIdentity;
    if (!currentPausedOpening(*ui, menu, target, identity)) return;
    if constexpr (&target == &book) {
        if (bookOpeningTrace.logTiming && bookOpeningTrace.updateRequested && !bookOpeningTrace.updateObserved) {
            bookOpeningTrace.updateObserved = true;
            char line[160]{};
            std::snprintf(line, sizeof(line), "Book observed stacked Update after request: result=%u texture=%u setup=%u jobs=%d\n",
                          unsigned(result), readBookTrace(menu).texture, unsigned(traceRead<unsigned char>(menu, 0xa6)),
                          servingThreadState());
            record(line);
        }
    }
    if (result != RE::UI_MESSAGE_RESULTS::kHandled) return;
    const auto flags = menu->menuFlags.underlying();
    const bool ready = [&] {
        if constexpr (&target == &book)
            return bookCanRelease(flags, ui->numPausesGame, traceRead<void*>(menu, 0x80) != nullptr,
                                  traceRead<unsigned char>(menu, 0xa6) == 1);
        else {
            const auto& lock = static_cast<const RE::LockpickingMenu*>(menu)->GetRuntimeData();
            const bool initialized = lock.init3DElements && lock.lockpickShiv && lock.pickModel &&
                                     lock.lockpickShiv->data && lock.pickModel->data;
            return lockCanRelease(flags, ui->numPausesGame, onNativeMainThread(thread), initialized);
        }
    }();
    const auto& name = message.menu;
    if (!ready || std::strcmp(name.c_str(), target.name) != 0) return;
    const auto found = ui->menuMap.find(name);
    if (found == ui->menuMap.end() || found->second.menu.get() != menu ||
        !rangeMatches(image + nativePauseSetter, traceCodef1bf80, sizeof(traceCodef1bf80))) return;

    // Native bookkeeping emits MenuModeChange. Publish ownership first so a
    // reentrant close can restore the cached flag through the close bridge.
    target.openedIdentity = identity;
    using SetPause = void (*)(RE::UI*, const RE::BSFixedString&, bool);
    reinterpret_cast<SetPause>(image + nativePauseSetter)(registeredUi, name, false);
    if (target.openedIdentity == identity) {
        if (menu->menuFlags.all(RE::IMenu::Flag::kPausesGame)) {
            target.openedIdentity = 0;
            return;
        }
        stickTraceMenus.refreshControllerInput(static_cast<EventSource*>(registeredUi));
    }
    if constexpr (&target == &lockpicking) lockUpdateOpening.store(0, std::memory_order_release);
    record(&target == &book ? "Book released native pause after page setup\n"
                           : "Lockpicking released native pause after main-thread setup\n");
}

void __declspec(noinline) traceBookAdvance(RE::IMenu* menu, float interval, std::uint32_t currentTime) {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    reinterpret_cast<Advance>(image + bookAdvanceCode.rva)(menu, interval, currentTime);
    const auto outgoing = GetLastError();
    if (active.load(std::memory_order_acquire) && caller == image + movieAdvanceReturn &&
        bookAdvanceTraceInstalled && menu) {
        const auto thread = GetCurrentThreadId();
        const auto* messageUi = lockedUi(thread);
        const auto* ui = messageUi ? messageUi : idleMovieUi(thread);
        if (ui && ui == registeredUi && bookOpeningTrace.identity == reinterpret_cast<std::uintptr_t>(menu) &&
            bookOpeningTrace.shown != BookClock::time_point{} &&
            traceRead<std::uintptr_t>(menu, 0) == image + bookVtable &&
            menu->menuFlags.all(RE::IMenu::Flag::kOnStack) && !offStack(*ui, menu)) {
            const auto snapshot = readBookTrace(menu);
            if (bookOpeningTrace.logTiming && !bookOpeningTrace.textureReady &&
                (!bookOpeningTrace.advanced || snapshot.texture)) {
                const auto* main = *reinterpret_cast<void* const*>(image + 0x2feb7a0);
                const auto mainThread = main ? traceRead<DWORD>(main, 0x20) : 0;
                char line[190]{};
                std::snprintf(line, sizeof(line),
                              "Book timing advance elapsed_ms=%.3f texture=%u jobs=%d tid=%lu main=%lu locks=%s pauses=%u\n",
                              bookElapsedMilliseconds(), snapshot.texture, snapshot.mode, thread, mainThread,
                              messageUi ? "message" : "movie", ui->numPausesGame);
                record(line);
                bookOpeningTrace.advanced = true;
                bookOpeningTrace.textureReady = snapshot.texture != 0;
            }
            if (bookQueueFallback && !messageUi && currentPausedOpening(*ui, menu, book, bookOpeningTrace.identity) &&
                bookCanRequestUpdate(bookOpeningTrace.updateRequested, onNativeMainThread(thread), snapshot.mode,
                                     snapshot.texture != 0, traceRead<std::uint32_t>(menu, 0xa8)) &&
                ownsCloseCall() && ownsTarget<book>()) {
                auto* queue = RE::UIMessageQueue::GetSingleton();
                // The stock Update can finish page setup. Keep the release in
                // the native message dispatcher, which verifies the opening.
                if (queue && recognizedQueue(*queue) && queueEmpty(*queue)) {
                    bookOpeningTrace.updateRequested = true;
                    using AddMessage = void (*)(RE::UIMessageQueue*, const RE::BSFixedString&,
                                                RE::UI_MESSAGE_TYPE, RE::IUIMessageData*);
                    reinterpret_cast<AddMessage>(image + nativeQueueAdd)(
                        queue, RE::BSFixedString(book.name), RE::UI_MESSAGE_TYPE::kUpdate, nullptr);
                    if (bookOpeningTrace.logTiming) record("Book requested a native Update after page readiness\n");
                } else if (bookOpeningTrace.logTiming && !bookOpeningTrace.updateQueueBlocked) {
                    bookOpeningTrace.updateQueueBlocked = true;
                    record("Book page ready; waiting for the verified idle UI queue\n");
                }
            }
        }
    }
    SetLastError(outgoing);
}

// The native dispatcher acquires the outer message CS before the UI spin
// lock. Try both in that order without waiting for either lock on Main.
class TryUiMessageLocks {
public:
    TryUiMessageLocks(RE::UI& ui, DWORD thread) noexcept {
        auto* outer = reinterpret_cast<CRITICAL_SECTION*>(image + 0x318B978);
        if (reinterpret_cast<std::uintptr_t>(outer->OwningThread) == thread ||
            !TryEnterCriticalSection(outer)) return;
        outer_ = outer;
        static_assert(sizeof(RE::BSSpinLock) == 8);
        auto* words = reinterpret_cast<volatile LONG*>(&ui.processMessagesLock);
        if (InterlockedCompareExchange(words + 1, 1, 0) != 0) return;
        InterlockedExchange(words, static_cast<LONG>(thread));
        uiLock_ = &ui.processMessagesLock;
    }

    ~TryUiMessageLocks() {
        if (uiLock_) uiLock_->Unlock();
        if (outer_) LeaveCriticalSection(outer_);
    }

    TryUiMessageLocks(const TryUiMessageLocks&) = delete;
    TryUiMessageLocks& operator=(const TryUiMessageLocks&) = delete;
    explicit operator bool() const noexcept { return uiLock_ != nullptr; }

private:
    CRITICAL_SECTION* outer_{};
    RE::BSSpinLock* uiLock_{};
};

void deliverJournalTabs() {
    const auto* ui = lockedUi(GetCurrentThreadId());
    if (!ui || ui != registeredUi)
        return recordJournalPhase(JournalPhase::locks, "Journal dispatcher lacks the native UI locks\n");

    const auto* menu = StickTraceMenus::focusedMenu(*ui);
    const auto identity = reinterpret_cast<std::uintptr_t>(menu);
    if (!menu || ui->numPausesGame != 0 || journal.openedIdentity != identity ||
        !ownsCloseCall() || !ownsTarget<journal>() || traceRead<std::uintptr_t>(menu, 0) != image + journalVtable ||
        !menu->uiMovie)
        return recordJournalPhase(JournalPhase::focus, "Journal dispatcher lacks unpaused Journal input ownership\n");

    recordJournalPhase(JournalPhase::ready, "Journal reached the native dispatcher delivery phase\n");
    unsigned expired{};
    AcquireSRWLockExclusive(&journalTabsLock);
    const auto key = journalTabs.take(identity, GetTickCount64(), &expired);
    ReleaseSRWLockExclusive(&journalTabsLock);
    if (expired && journalTabExpirations.fetch_add(1, std::memory_order_relaxed) < 16)
        record("Journal discarded expired tab input before delivery\n");
    if (key != 0x65 && key != 0x68) return;

    // Stock type-6 Journal messages end in this same Scaleform virtual call.
    // Use immutable key pairs with process lifetime. The engine key factory
    // writes to a shared non-atomic pool from other input paths.
    using Event = RE::GFxEvent::EventType;
    static_assert(static_cast<unsigned>(Event::kKeyDown) == 5 && static_cast<unsigned>(Event::kKeyUp) == 6);
    static_assert(RE::GFxKey::kKP_5 == 0x65 && RE::GFxKey::kKP_8 == 0x68);
    static const RE::GFxKeyEvent leftDown(Event::kKeyDown, RE::GFxKey::kKP_5, 0, 0, {});
    static const RE::GFxKeyEvent leftUp(Event::kKeyUp, RE::GFxKey::kKP_5, 0, 0, {});
    static const RE::GFxKeyEvent rightDown(Event::kKeyDown, RE::GFxKey::kKP_8, 0, 0, {});
    static const RE::GFxKeyEvent rightUp(Event::kKeyUp, RE::GFxKey::kKP_8, 0, 0, {});
    const auto movie = menu->uiMovie;
    movie->HandleEvent(key == 0x65 ? leftDown : rightDown);
    movie->HandleEvent(key == 0x65 ? leftUp : rightUp);
    if (journalTabDeliveries.fetch_add(1, std::memory_order_relaxed) < 32)
        record(key == 0x65 ? "Journal dispatched Tab Left to the focused movie\n"
                           : "Journal dispatched Tab Right to the focused movie\n");
}

constexpr std::uintptr_t journalDrainCall = 0xf1b248;
using DrainUiCommands = void (*)(RE::UIMessageQueue*);
std::atomic<DrainUiCommands> journalDrainOriginal{};

void __declspec(noinline) drainJournalTabs(RE::UIMessageQueue* queue) {
    const auto incoming = GetLastError();
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (caller == image + journalDrainCall + 5 && active.load(std::memory_order_acquire) &&
        journalTabsOpen.load(std::memory_order_acquire)) {
        try {
            deliverJournalTabs();
        } catch (...) {
            record("Journal tab delivery raised a native exception\n");
        }
    }
    SetLastError(incoming);
    journalDrainOriginal.load(std::memory_order_acquire)(queue);
}

std::uintptr_t qualifiedJournalQueueDrain() noexcept {
    if (matchesTraceRanges(journalDrainRanges)) return image + 0xf1fbc0;

    // SKSEVR's UI task hook replaces only the rel32 operand at 0xf1b248.
    // Its wrapper calls Skyrim's original queue routine before its UI tasks.
    if (!matchesExcept(journalDrainRanges[0], journalDrainCall + 1, 4)) {
        record("Journal queue drain or key pool reset differs outside the SKSE UI call\n");
        return 0;
    }
    const auto original = readCallTarget(image + journalDrainCall);
    const auto target = moduleCallTarget(original, GetModuleHandleW(L"sksevr_1_4_15.dll"));
    constexpr unsigned char loadEngineBase[]{0x48, 0x83, 0xec, 0x58, 0x48, 0x8b, 0x05};
    constexpr unsigned char addQueueRva[]{0x48, 0x05, 0xc0, 0xfb, 0xf1, 0x00, 0x48, 0x89, 0x05};
    constexpr unsigned char callQueue[]{0xff, 0xd0};
    if (!target || !rangeMatches(target, loadEngineBase, sizeof(loadEngineBase)) ||
        !rangeMatches(target + 0xb, addQueueRva, sizeof(addQueueRva)) ||
        !rangeMatches(target + 0x18, callQueue, sizeof(callQueue))) {
        record("Journal could not recognize the SKSE UI queue forwarder at RVA 0xf1b248\n");
        return 0;
    }
    std::int32_t displacement{};
    std::uintptr_t engineBase{};
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(target + 7),
                           &displacement, sizeof(displacement), nullptr) ||
        !ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(target + 0xb + displacement),
                           &engineBase, sizeof(engineBase), nullptr) || engineBase != image) {
        record("Journal SKSE UI queue forwarder uses an unexpected engine base\n");
        return 0;
    }
    record("Journal verified the SKSE UI queue forwarder\n");
    return original;
}

bool installJournalDrainHandoff() noexcept try {
    const auto site = image + journalDrainCall;
    const auto original = qualifiedJournalQueueDrain();
    if (!original) return false;
    static_assert(journalDrainCall % 8 == 0);
    InputWord stock{};
    std::memcpy(stock.data(), reinterpret_cast<const void*>(site), stock.size());
    // Compare the whole published word, including the original next instruction.
    const auto& range = journalDrainRanges[0];
    const auto* expected = range.bytes.data() + (journalDrainCall - range.rva);
    if (readCallTarget(site) != original || stock[0] != expected[0] ||
        std::memcmp(stock.data() + 5, expected + 5, 3) != 0) return false;
    auto replacement = stock;
    constexpr std::array<unsigned char, 0> arguments{};
    if (!prepareInputCall(replacement, site, 0, arguments, &drainJournalTabs)) return false;
    journalDrainOriginal.store(reinterpret_cast<DrainUiCommands>(original), std::memory_order_release);
    return exchangeCloseCall(reinterpret_cast<void*>(site), std::bit_cast<std::uint64_t>(stock),
                             std::bit_cast<std::uint64_t>(replacement));
} catch (...) {
    return false;
}

void updateLockpickingOnMain() {
    const auto thread = GetCurrentThreadId();
    if (!onNativeMainThread(thread) || servingThreadState() != 0) return;
    auto* ui = *reinterpret_cast<RE::UI* const*>(image + 0x1F83200);
    if (!ui || ui != registeredUi) return;
    const TryUiMessageLocks locks(*ui, thread);
    if (!locks || !ownsCloseCall() || !ownsTarget<lockpicking>()) return;

    const auto identity = lockUpdateOpening.load(std::memory_order_acquire);
    if (!identity || identity != lockOpeningIdentity) return;
    const RE::BSFixedString name(lockpicking.name);
    const auto found = ui->menuMap.find(name);
    if (found == ui->menuMap.end() || found->second.menu.get() != reinterpret_cast<RE::IMenu*>(identity)) return;
    const auto menu = found->second.menu;
    if (!currentPausedOpening(*ui, menu.get(), lockpicking, identity) || !menu->uiMovie) return;
    const auto* focused = StickTraceMenus::focusedMenu(*ui);
    if (focused && focused != menu.get()) return;

    // Use the original native route, which establishes its own allocator
    // context and checks Main before it loads and initializes both models.
    // Give an ordinary initialized Update priority and request at most one.
    const auto& native = static_cast<const RE::LockpickingMenu*>(menu.get())->GetRuntimeData();
    if (!lockCanRequestUpdate(menu->menuFlags.underlying(), ui->numPausesGame, native.init3DElements)) return;
    lockUpdateOpening.store(0, std::memory_order_release);
    RE::UIMessage message{};
    message.menu = name;
    message.type = RE::UI_MESSAGE_TYPE::kUpdate;
    record("Lockpicking calling one native Update on Main\n");
    const auto result = lockpicking.original.load(std::memory_order_acquire)(menu.get(), message);
    releaseInitializedPause<lockpicking>(menu.get(), message, result);
    if (lockOpeningIdentity == identity && lockpicking.openedIdentity != identity) {
        const auto& after = static_cast<const RE::LockpickingMenu*>(menu.get())->GetRuntimeData();
        char line[160]{};
        std::snprintf(line, sizeof(line), "Lockpicking Update retained pause result=%u setup=%u shiv=%u pick=%u\n",
                      unsigned(result), unsigned(after.init3DElements),
                      unsigned(bool(after.lockpickShiv && after.lockpickShiv->data)),
                      unsigned(bool(after.pickModel && after.pickModel->data)));
        record(line);
    }
}

constexpr std::uintptr_t lockFrameCall = 0x5bb1d0;
constexpr std::uintptr_t lockFrameCounter = 0xc3eae0;

void __declspec(noinline) afterLockFrameJoin(void* counter) {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    reinterpret_cast<void (*)(void*)>(image + lockFrameCounter)(counter);
    const auto outgoing = GetLastError();
    if (caller == image + lockFrameCall + 5 && active.load(std::memory_order_acquire) &&
        lockUpdateOpening.load(std::memory_order_acquire)) {
        try {
            updateLockpickingOnMain();
        } catch (...) {
            record("Lockpicking main-thread Update raised a native exception\n");
        }
    }
    SetLastError(outgoing);
}

bool installLockFrameHandoff(bool chainForeign) noexcept try {
    using soulsInventory::native::contract::lateMain;
    const Range mainAfterJoin{0x5bb16e, lateMain};
    const Range frames[]{mainAfterJoin, {0x57cba0, soulsInventory::native::contract::join}};
    if (!matchesTraceRanges(frames, "Lockpicking native frame or join differs")) return false;

    // Engine Fixes can replace just ScrapHeap::SetKeepPages with RET and
    // INT3 padding. Forward the installed routine in either case. The join,
    // not this allocator call, establishes the handoff's frame position.
    constexpr std::array<unsigned char, 4> engineFixesKeepPages{0xc3, 0xcc, 0xcc, 0xcc};
    const bool stockCounter = matchesTraceRanges(lockCounterRanges);
    const bool compatibleCounter = !stockCounter && chainForeign && GetModuleHandleW(L"EngineFixes.dll") &&
        rangeMatches(image + lockFrameCounter, engineFixesKeepPages.data(), engineFixesKeepPages.size());
    if (!stockCounter && !compatibleCounter) {
        record("Lockpicking ScrapHeap::SetKeepPages differs at RVA 0xc3eae0\n");
        return false;
    }

    // Replace one aligned CALL word, preserving the original counter and
    // the three bytes of the caller's following instruction.
    static_assert(lockFrameCall % 8 == 0);
    InputWord stock{};
    std::copy_n(lateMain.begin() + (lockFrameCall - mainAfterJoin.rva), stock.size(), stock.begin());
    auto replacement = stock;
    const auto site = image + lockFrameCall;
    constexpr std::array<unsigned char, 0> arguments{};
    if (!prepareInputCall(replacement, site, 0, arguments, &afterLockFrameJoin)) {
        record("Lockpicking could not prepare the frame trampoline\n");
        return false;
    }
    if (!exchangeCloseCall(reinterpret_cast<void*>(site), std::bit_cast<std::uint64_t>(stock),
                           std::bit_cast<std::uint64_t>(replacement))) {
        record("Lockpicking could not publish the frame call at RVA 0x5bb1d0\n");
        return false;
    }
    if (compatibleCounter) record("Lockpicking frame handoff preserved Engine Fixes' ScrapHeap replacement\n");
    return true;
} catch (...) {
    record("Lockpicking could not allocate the frame trampoline\n");
    return false;
}

bool queueEmpty(RE::UIMessageQueue& queue) noexcept {
    auto& native = queue.messages;
    static_assert(offsetof(RE::BSTCommonMessageQueue<RE::UIMessage*>, lock) == 8);
    using Queue = RE::BSTCommonStaticMessageQueue<RE::UIMessage*, 100>;
    static_assert(offsetof(Queue, numEntries) == 0x330);
    auto* lock = reinterpret_cast<volatile LONG*>(&native.lock);
    if (InterlockedCompareExchange(lock, 1, 0) != 0) return false;
    const bool empty = native.numEntries == 0;
    InterlockedExchange(lock, 0);
    return empty;
}

bool recognizedQueue(const RE::UIMessageQueue& queue) noexcept {
    const auto table = *reinterpret_cast<const std::uintptr_t* const*>(&queue.messages);
    return table == reinterpret_cast<const std::uintptr_t*>(image + messageQueueTable) &&
        table[1] == image + 0xf1f260 && table[3] == image + 0xf1f210 &&
        table[5] == image + 0xf1e6b0 && table[6] == image + 0xf1e640;
}

template<Target& target>
void __declspec(noinline) advanceDistance(RE::IMenu* menu, float interval, std::uint32_t currentTime) {
    const auto caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    reinterpret_cast<Advance>(image + movieAdvance)(menu, interval, currentTime);
    const auto outgoing = GetLastError();
    if (active.load(std::memory_order_acquire) && caller == image + movieAdvanceReturn &&
        ownsCloseCall() && ownsHideCall() && target.advanceInstalled && ownsProcess(target)) {
        const auto* ui = idleMovieUi(GetCurrentThreadId());
        if (ui && ui == registeredUi && target.handle && currentDistanceMenu(target, *ui, menu)) {
            const auto now = GetTickCount64();
            if (now >= target.nextDistanceSample) {
                target.nextDistanceSample = now + 200;
                auto* queue = RE::UIMessageQueue::GetSingleton();
                if (queue && recognizedQueue(*queue)) {
                    auto& close = target.distanceClose;
                    // An unmatched hide may be dropped without invoking any menu.
                    // Under the Advance and queue locks, an empty queue proves that
                    // no previous reference to this tag remains in flight.
                    if (close.pending && queueEmpty(*queue)) close.pending = 0;
                    if (close.observe(targetDistance(target), distanceLimit())) {
                        close.queue();
                        queue->AddMessage(RE::BSFixedString(target.name), RE::UI_MESSAGE_TYPE::kHide, &target.closeTag);
                    }
                }
            }
        }
    }
    SetLastError(outgoing);
}

template<Target& target>
void enableDistance() noexcept {
    if (!target.installed) return;
    auto& slot = advanceSlot(target);
    auto expected = reinterpret_cast<Advance>(image + movieAdvance);
    DWORD prior{}, ignored{};
    if (!VirtualProtect(&slot, sizeof(slot), PAGE_READWRITE, &prior)) return;
    const bool published = std::atomic_ref<Advance>(slot).compare_exchange_strong(expected, &advanceDistance<target>);
    const bool restored = VirtualProtect(&slot, sizeof(slot), prior, &ignored) ||
                          VirtualProtect(&slot, sizeof(slot), prior, &ignored);
    target.advanceInstalled = published && restored;
    if (!target.advanceInstalled) record("Auto-close refused by movie handler ownership or protection\n");
}

void installDistance() noexcept {
    if (configuredMenus.autoCloseDistance == 0 ||
        (!container.installed && !barter.installed && !gift.installed)) return;
    for (const auto& range : autoCloseRanges) {
        if (!rangeMatches(image + range.rva, range.bytes.data(), range.bytes.size())) {
            record("Auto-close inactive: native distance or queue contract differs\n");
            return;
        }
    }
    try {
        if (!prepareHideCall()) {
            record("Auto-close inactive: native Hide publication refused\n");
            return;
        }
    } catch (...) {
        record("Auto-close inactive: native Hide relay could not be prepared\n");
        return;
    }
    enableDistance<container>();
    enableDistance<barter>();
    enableDistance<gift>();
    if (container.advanceInstalled || barter.advanceInstalled || gift.advanceInstalled)
        record("Enabled distance auto-close on qualified item menus\n");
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

void install(MenuSettings settings, bool chainForeign) noexcept {
    if ((!settings.any() && !settings.journalInputTrace && !settings.menuDiagnostics) || attempted.test_and_set()) return;
    try {
        if (auto dir = SKSE::log::log_directory()) {
            logHandle = CreateFileW((*dir / L"SkyrimSoulsVR-controller-menus.log").c_str(), GENERIC_WRITE,
                                    FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
    } catch (...) {}
    // Find the engine by name. MEASURED 2026-11-24: in one start GetModuleHandleW(nullptr) returned a
    // 32 KB image instead of SkyrimVR.exe at DataLoaded, which made the byte contract fail.
    const auto named = GetModuleHandleW(L"SkyrimVR.exe");
    const auto main = GetModuleHandleW(nullptr);
    image = reinterpret_cast<std::uintptr_t>(named ? named : main);
    if (named && main && named != main) {
        char owner[320]{};
        describeOwner(owner, sizeof(owner), main);
        char line[448]{};
        std::snprintf(line, sizeof(line), "Process main module reported as %s (%s); using SkyrimVR.exe\n", owner,
                      headerSummary(reinterpret_cast<std::uintptr_t>(main)).data());
        record(line);
    }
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
            char line[112]{};
            std::snprintf(line, sizeof(line), "Stock engine contract differs at RVA 0x%llx; controller menus inactive\n",
                          static_cast<unsigned long long>(range.rva));
            record(line);
            return;
        }
    }
#ifdef SOULS_TEST_FOREIGN_HANDLER
    if (!exchangeSlot(inventory, reinterpret_cast<Process>(image + inventory.process), &testForeignHandler))
        record("TEST: could not plant the stand-in foreign Inventory handler\n");
#endif
    registeredUi = *reinterpret_cast<RE::UI* const*>(image + 0x1F83200);
    if (!registeredUi) { record("UI unavailable at DataLoaded\n"); return; }
    const bool journalInputHooks = (settings.journalInputTrace || settings.journalBrowseExperiment) &&
                                   onJournalProbeDesktop() && installJournalInputHooks(settings.journalInputTrace);
    if (settings.journalInputTrace)
        record(journalInputHooks ? "Journal input trace enabled for native admission and button dispatch\n"
                                 : "Journal input trace refused; stock input retained\n");
    const bool diagnose = settings.menuDiagnostics && onJournalProbeDesktop();
    const bool lockInitialization = (settings.lockpicking || diagnose) && matchesLockStartup(chainForeign);
    if (diagnose) {
        installProcessTrace<book>(settings.book, matchesTraceRanges(bookTraceRanges), chainForeign);
        installProcessTrace<lockpicking>(settings.lockpicking, lockInitialization, chainForeign);
        record(publishTrace(lockpickingThumbstickSlot, lockpickingThumbstickCode, &observeLockInput)
                   ? "Lockpicking input trace installed\n" : "Lockpicking input trace refused\n");
    } else if (settings.menuDiagnostics) {
        record("Menu diagnostics refused on this desktop\n");
    }
    const bool wantsPriority = settings.menuControllerPriority && settings.any();
    followerInputDiagnostics = settings.menuDiagnostics && settings.followerGear && wantsPriority;
    const bool priority = wantsPriority && installControllerPriority(chainForeign);
    if (priority && settings.followerGear) {
        followerContextVerified = matchesTraceRanges(followerContextRanges);
        dialogueTradeInstalled = chainForeign && followerContextVerified && qualifyDialogueTradeRouting(originalMenuInput.load(std::memory_order_acquire));
        followerRoutingEnabled = dialogueTradeInstalled || followerInputDiagnostics;
        if (followerInputDiagnostics)
            record(followerContextVerified ? "Follower input and context observation enabled\n"
                                           : "Follower input observation enabled; context stack bytes differ\n");
        if (chainForeign && GetModuleHandleW(L"DialogueMovementEnabler.dll"))
            record(dialogueTradeInstalled ? "Follower trade can take controller input from verified dialogue remapping\n"
                                   : "Follower trade: installed dialogue input chain was not qualified\n");
    }
    const bool observeJump = diagnose && publishTrace(jumpThumbstickSlot, jumpThumbstickCode, &observePlayerStick<true>);
    const bool observeSneak = diagnose && publishTrace(sneakThumbstickSlot, sneakThumbstickCode, &observePlayerStick<false>);
    const bool menuSinkInstalled = priority || observeJump || observeSneak;
    if (menuSinkInstalled) {
        registeredUi->AddEventSink(&stickTraceMenus);
        stickTraceMenus.trace.store(diagnose, std::memory_order_relaxed);
        controllerPriorityInstalled.store(priority, std::memory_order_release);
    }
    if (wantsPriority)
        record(priority ? "Focused menu controller priority installed\n"
                        : "Controller priority refused: native ownership or input dispatch differs\n");
    if (observeJump) record("Jump observation installed\n");
    if (observeSneak) record("Sneak observation installed\n");
    if (!settings.any()) return;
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
    if (!ownsCloseCall()) return;

    if (settings.selector && settings.inventory) {
        // Preserve atomic publication for the original pair when both are enabled.
        if (bindOriginal(selector, chainForeign) && bindOriginal(inventory, chainForeign))
            paired = publishPair();
        record(paired ? "Enabled native TweenMenu and InventoryMenu Show and close; stock UI scheduling\n"
                      : "Controller pair unavailable; TweenMenu and InventoryMenu stay stock\n");
    } else {
        if (settings.selector)
            record(publishIndividual<selector>(chainForeign) ? "Enabled native TweenMenu Show and close\n"
                                                              : "TweenMenu stays stock\n");
        if (settings.inventory)
            record(publishIndividual<inventory>(chainForeign) ? "Enabled native InventoryMenu Show and close\n"
                                                               : "InventoryMenu stays stock\n");
    }
    if (settings.magic)
        record(publishIndividual<magic>(chainForeign) ? "Enabled native MagicMenu Show and close\n"
                                                      : "MagicMenu stays stock\n");
    if (settings.favorites)
        record(publishIndividual<favorites>(chainForeign) ? "Enabled native FavoritesMenu Show and close\n"
                                                          : "FavoritesMenu stays stock\n");
    configuredMenus = settings;
    if (settings.followerGear) {
        followerContract = std::all_of(std::begin(followerRanges), std::end(followerRanges), [](Range range) {
            return rangeMatches(image + range.rva, range.bytes.data(), range.bytes.size());
        });
        if (!followerContract) record("Follower gear native identity contract differs; follower gear stays stock\n");
    }
    if (settings.container || settings.pickpocket || followerContract) {
        if (rangeMatches(image + containerModeCheck, containerModeEntry, sizeof(containerModeEntry)) &&
            publishIndividual<container>(chainForeign))
            record("Enabled native ContainerMenu Show and close for configured modes\n");
        else
            record("ContainerMenu stays stock\n");
    }
    if (settings.barter)
        record(publishIndividual<barter>(chainForeign) ? "Enabled native BarterMenu Show and close\n"
                                                       : "BarterMenu stays stock\n");
    if (settings.gift)
        record(publishIndividual<gift>(chainForeign) ? "Enabled native GiftMenu Show and close\n"
                                                     : "GiftMenu stays stock\n");
    auto publishVerified = [&]<Target& target>(bool requested, Range flags) {
        if (!requested) return;
        const bool installed = rangeMatches(image + flags.rva, flags.bytes.data(), flags.bytes.size()) &&
                               publishIndividual<target>(chainForeign);
        char line[96]{};
        std::snprintf(line, sizeof(line), "%s %s\n", target.name,
                      installed ? "enabled for native Show and close" : "stays stock");
        record(line);
    };
    if (settings.book && !matchesTraceRanges(bookTraceRanges))
        record("Book initialization contract differs; Book stays stock\n");
    else
        publishVerified.operator()<book>(settings.book, bookFlags);
    if (settings.lockpicking && !lockInitialization)
        record("Lockpicking initialization contract differs; Lockpicking stays stock\n");
    else
        publishVerified.operator()<lockpicking>(settings.lockpicking, lockpickingFlags);
    if (lockpicking.installed) {
        const Range setter{nativePauseSetter, traceCodef1bf80};
        lockDeferredEnabled = matchesTraceRanges(traceDispatchRanges) && matchesTraceRanges(lockDeferredRanges) &&
                              matchesTraceRanges({&setter, 1});
        record(lockDeferredEnabled ? "Lockpicking native setup handoff armed\n"
                                   : "Lockpicking setup handoff refused; stock pause retained\n");
        // The fallback invokes the slot's original directly. Preserve the
        // independently verified Engine Fixes call inside the stock handler.
        lockFrameHandoff = lockDeferredEnabled &&
            lockpicking.original.load(std::memory_order_acquire) == reinterpret_cast<Process>(image + lockpicking.process) &&
            matchesTraceRanges(lockFrameRanges, "Lockpicking Update or UI-lock contract differs") &&
            installLockFrameHandoff(chainForeign);
        record(lockFrameHandoff ? "Lockpicking one-shot main-thread Update armed\n"
                                : "Lockpicking main-thread Update fallback unavailable\n");
    }
    if ((diagnose || settings.bookDeferredUnpause) && book.installed) {
        constexpr Range movieContext[]{{0xF1B45C, closeCodef1b45c}, {0xF1B68E, closeCodef1b68e},
                                       {movieAdvance, closeCodef2a440}};
        // Reuse the native queue verified for distance close. For stacked
        // Update the dispatcher retains a menu reference, and stock Fader
        // calls this same pause setter from its own stacked Update handler.
        constexpr Range bookQueueContext[]{{nativeQueueAdd, closeCode175a10}, {0xf1f210, closeCodef1f210},
                                           {0xf1f260, closeCodef1f260}, {0xf1e640, closeCodef1e640},
                                           {0xf1e6b0, closeCodef1e6b0}};
        // Qualification is on the native handler and the observed object after
        // the installed chain returns. The first callback can be another mod.
        bookDeferredEnabled = settings.bookDeferredUnpause && matchesTraceRanges(traceDispatchRanges) &&
                              matchesTraceRanges(bookDeferredRanges) && matchesBookPresentation(chainForeign);
        bookQueueFallback = bookDeferredEnabled && matchesTraceRanges(bookTraceRanges) &&
                            matchesTraceRanges(bookQueueContext);
        bookAdvanceTraceInstalled = (diagnose || bookQueueFallback) && matchesTraceRanges(movieContext) &&
                                    matchesTraceRanges(stickOwnershipRanges) &&
                                    publishTrace(bookAdvanceSlot, bookAdvanceCode, &traceBookAdvance);
        bookTimingEnabled = diagnose && bookAdvanceTraceInstalled;
        if (diagnose)
            record(bookTimingEnabled ? "Book native AdvanceMovie timing installed\n"
                                     : "Book timing refused: native movie ownership or slot differs\n");
        if (settings.bookDeferredUnpause)
            record(bookDeferredEnabled ? "Book deferred pause release armed\n"
                                       : "Book deferred pause release refused; stock pause retained\n");
    }
    publishVerified.operator()<training>(settings.training, trainingFlags);
    if (settings.journalBrowseExperiment) {
        const bool verified = rangeMatches(image + journalFlags.rva, journalFlags.bytes.data(), journalFlags.bytes.size());
        const bool enabled = onJournalProbeDesktop() && verified && publishIndividual<journal>(false);
        journalTabHandoff = enabled && journalInputHooks &&
                            matchesTraceRanges(journalTabRanges, "Journal tab or UI dispatch contract differs") &&
                            matchesTraceRanges(stickOwnershipRanges, "Journal input ownership differs") &&
                            installJournalDrainHandoff();
        // The bridge only unpauses Journal when the tab handoff is armed.
        record(!enabled             ? "Journal Menu left stock\n"
               : journalTabHandoff ? "Journal Menu enabled\n"
                                   : "Journal tab handoff refused; Journal Menu left stock\n");
    }
    if (bookAdvanceTraceInstalled && !menuSinkInstalled) registeredUi->AddEventSink(&stickTraceMenus);
    installDistance();
    const bool installed = std::any_of(targets.begin(), targets.end(), [](auto* target) { return target->installed; });
    active.store(ownsCloseCall() && (paired || installed), std::memory_order_release);
}

bool isActive() noexcept { return active.load(std::memory_order_acquire); }
}

