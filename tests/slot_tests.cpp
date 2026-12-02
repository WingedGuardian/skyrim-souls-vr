// Exercises the compiled publication/forwarding implementation with data-only fixture pages.
#include "controller_menus.cpp"
#include <cstdlib>

namespace controllerMenus {
unsigned tests{}, stockCalls{};
void expect(bool condition, const char* label) {
    if (!condition) { std::fprintf(stderr, "Failed: %s\n", label); std::exit(1); }
    ++tests;
}
RE::UI_MESSAGE_RESULTS stock(RE::IMenu*, RE::UIMessage&) {
    ++stockCalls;
    SetLastError(171);
    return RE::UI_MESSAGE_RESULTS::kPassOn;
}
RE::UI_MESSAGE_RESULTS foreign(RE::IMenu*, RE::UIMessage&) {
    return RE::UI_MESSAGE_RESULTS::kIgnore;
}
EventSource* expectedSource{};
const RE::MenuOpenCloseEvent* expectedEvent{};
unsigned closeCalls{};
void fakeStockClose(EventSource* source, const RE::MenuOpenCloseEvent* event) {
    expect(source == expectedSource && event == expectedEvent, "original dispatch receives both verified ABI arguments");
    expect(GetLastError() == 347, "bridge preserves last error on entry to stock dispatch");
    ++closeCalls;
    SetLastError(349);
}

// Execute both the original rel32 CALL and the patched call through the
// actual native bridge. The fixture owns these pages and uses no game state.
void testCloseCall() {
    auto* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    expect(memory != nullptr, "allocate executable fixture");
    constexpr unsigned char code[] = {
        0x48, 0x83, 0xec, 0x28, 0x90, 0x90, 0x90, 0x90, // reserve Win64 shadow space, align CALL
        0xe8, 0, 0, 0, 0,
        0x48, 0x83, 0xc4, 0x28, 0xc3
    };
    std::memcpy(memory, code, sizeof(code));
    auto* site = memory + 8;
    auto emitRelay = [](unsigned char* at, DispatchClose target) {
        constexpr unsigned char jump[] = {0xff, 0x25, 0, 0, 0, 0};
        std::memcpy(at, jump, sizeof(jump));
        const auto address = reinterpret_cast<std::uintptr_t>(target);
        std::memcpy(at + sizeof(jump), &address, sizeof(address));
    };
    emitRelay(memory + 64, &fakeStockClose);
    emitRelay(memory + 96, &dispatchClose);
    constexpr std::int32_t stockOffset = 64 - 13, replacementOffset = 96 - 13;
    std::memcpy(site + 1, &stockOffset, sizeof(stockOffset));
    std::uint64_t stockWord{};
    std::memcpy(&stockWord, site, sizeof(stockWord));
    auto patch = std::bit_cast<std::array<unsigned char, 8>>(stockWord);
    std::memcpy(patch.data() + 1, &replacementOffset, sizeof(replacementOffset));
    const auto replacement = std::bit_cast<std::uint64_t>(patch);
    DWORD old{};
    expect(VirtualProtect(memory, 4096, PAGE_EXECUTE_READ, &old) != 0, "fixture page is executable and protected");
    expect(FlushInstructionCache(GetCurrentProcess(), memory, 4096) != 0, "flush original fixture");
    const auto call = reinterpret_cast<DispatchClose>(memory);
    expectedSource = reinterpret_cast<EventSource*>(memory + 200);
    expectedEvent = reinterpret_cast<const RE::MenuOpenCloseEvent*>(memory + 300);
    SetLastError(347);
    call(expectedSource, expectedEvent);
    expect(closeCalls == 1 && GetLastError() == 349, "fixture stock close forwards");
    stockClose.store(&fakeStockClose);
    active.store(false);
    expect(!exchangeCloseCall(site + 1, stockWord, replacement), "unaligned close call refuses");
    expect(!exchangeCloseCall(site, stockWord ^ 0x10000, replacement), "changed close instruction refuses");
    expect(std::memcmp(site, &stockWord, sizeof(stockWord)) == 0, "foreign bytes preserved");
    expect(exchangeCloseCall(site, stockWord, replacement), "publish verified rel32 close bridge");
    expect(std::memcmp(site + 5, code + 13, 5) == 0, "post-close instructions preserved");
    MEMORY_BASIC_INFORMATION protection{};
    VirtualQuery(site, &protection, sizeof(protection));
    expect(protection.Protect == PAGE_EXECUTE_READ, "close code page protection restored");
    SetLastError(347);
    call(expectedSource, expectedEvent);
    expect(closeCalls == 2 && GetLastError() == 349, "inactive close bridge forwards stock exactly once");
    expect(VirtualFree(memory, 0, MEM_RELEASE) != 0, "release executable fixture");
}

unsigned hideCalls{};
void* expectedHideReturn{};
RE::IUIMessageData ordinaryPayload;

RE::UI_MESSAGE_RESULTS __declspec(noinline) fakeStockHide(RE::IMenu*, RE::UIMessage& message) {
    expect(message.data == &ordinaryPayload && message.type == RE::UI_MESSAGE_TYPE::kHide,
           "ordinary Hide retains its native type and payload");
    expect(GetLastError() == 901, "Hide bridge preserves incoming last error");
    expect(_ReturnAddress() == expectedHideReturn, "ordinary Hide retains the original return address");
    ++hideCalls;
    SetLastError(903);
    return RE::UI_MESSAGE_RESULTS::kPassOn;
}

void testHideDispatch() {
    auto* memory = static_cast<std::byte*>(VirtualAlloc(nullptr, 0x3190000, MEM_RESERVE, PAGE_NOACCESS));
    expect(memory != nullptr, "reserve fake UI address ranges");
    image = reinterpret_cast<std::uintptr_t>(memory);
    for (const auto offset : {0x318b000u, 0x1f83000u})
        expect(VirtualAlloc(memory + offset, 4096, MEM_COMMIT, PAGE_READWRITE) != nullptr,
               "commit only the fake lock and singleton pages");
    auto* cs = reinterpret_cast<CRITICAL_SECTION*>(memory + 0x318b978);
    cs->OwningThread = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(GetCurrentThreadId()));
    cs->RecursionCount = 1;
    alignas(RE::UI) std::array<std::byte, sizeof(RE::UI)> ui{};
    auto* lock = reinterpret_cast<std::uint32_t*>(ui.data() + 0x158);
    lock[0] = static_cast<std::uint32_t>(GetCurrentThreadId());
    lock[1] = 1;
    registeredUi = reinterpret_cast<RE::UI*>(ui.data());
    *reinterpret_cast<RE::UI**>(memory + 0x1f83200) = registeredUi;

    Process table[]{nullptr, nullptr, nullptr, nullptr, &fakeStockHide};
    Process* object = table;
    auto* menu = reinterpret_cast<RE::IMenu*>(&object);
    alignas(RE::UIMessage) std::byte storage[sizeof(RE::UIMessage)]{};
    auto& message = *::new (storage) RE::UIMessage{};
    message.type = RE::UI_MESSAGE_TYPE::kHide;
    message.data = &ordinaryPayload;
    auto* code = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    expect(code != nullptr, "allocate executable Hide relay fixture");
    // Save RDI, supply the original game's menu register, and call the actual relay.
    constexpr unsigned char entry[] = {0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xf9,
        0xe8,51,0,0,0,0x48,0x83,0xc4,0x20,0x5f,0xc3};
    std::memcpy(code, entry, sizeof(entry));
    const auto relay = makeHideRelay();
    std::memcpy(code + 64, relay.data(), relay.size());
    DWORD prior{};
    expect(VirtualProtect(code, 4096, PAGE_EXECUTE_READ, &prior) != 0, "protect executable Hide relay fixture");
    expect(FlushInstructionCache(GetCurrentProcess(), code, 4096) != 0, "flush Hide relay fixture");
    expectedHideReturn = code + 13;
    const auto executeHide = reinterpret_cast<Process>(code);
    SetLastError(901);
    expect(executeHide(menu, message) == RE::UI_MESSAGE_RESULTS::kPassOn && hideCalls == 1 &&
           GetLastError() == 903, "stock Hide forwards through the compiled dispatcher");

    container.distanceClose.begin();
    container.distanceClose.queue();
    container.distanceClose.begin();
    active.store(true);
    message.data = &container.closeTag;
    SetLastError(905);
    expect(executeHide(menu, message) == RE::UI_MESSAGE_RESULTS::kIgnore && hideCalls == 1 &&
           !message.data && !container.distanceClose.pending && GetLastError() == 905,
           "compiled Hide dispatcher drops the old tag after the same menu reopens");
    message.data = &container.closeTag;
    expect(bridge<container>(menu, message) == RE::UI_MESSAGE_RESULTS::kIgnore && !message.data,
           "a bypassed shared dispatcher cannot pass the tag through the owned menu slot");
    active.store(false);
    registeredUi = nullptr;
    expect(VirtualFree(code, 0, MEM_RELEASE) != 0, "release executable Hide relay fixture");
    expect(VirtualFree(memory, 0, MEM_RELEASE) != 0, "release fake UI address ranges");
}

RE::PlayerInputHandler* expectedStickHandler{};
RE::ThumbstickEvent* expectedStickEvent{};
RE::PlayerControlsData* expectedStickData{};
unsigned stickCalls{};

void fakePlayerStick(RE::PlayerInputHandler* handler, RE::ThumbstickEvent* event, RE::PlayerControlsData* data) {
    expect(handler == expectedStickHandler && event == expectedStickEvent && data == expectedStickData,
           "relay preserves native thumbstick call arguments");
    expect(GetLastError() == 879, "relay preserves last error before the current handler");
    ++stickCalls;
}

void testPlayerStickDispatch() {
    auto* code = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    expect(code != nullptr, "allocate executable PlayerControls relay fixture");
    constexpr unsigned char entry[] = {
        0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0xf1, // establish stock RSI and Win64 shadow space
        0x48, 0x8b, 0x01, 0xe8, 48, 0, 0, 0,            // load vtable to RAX and call the relay
        0x48, 0x83, 0xc4, 0x20, 0x5e, 0xc3
    };
    std::memcpy(code, entry, sizeof(entry));
    const auto relay = makePlayerStickRelay();
    std::memcpy(code + 64, relay.data(), relay.size());
    DWORD prior{};
    expect(VirtualProtect(code, 4096, PAGE_EXECUTE_READ, &prior) != 0, "protect executable stick relay fixture");
    expect(FlushInstructionCache(GetCurrentProcess(), code, 4096) != 0, "flush stick relay fixture");

    const auto execute = reinterpret_cast<PlayerStick>(code);
    const PlayerStick table[5]{nullptr, nullptr, nullptr, nullptr, &fakePlayerStick};
    const PlayerStick* object = table;
    expectedStickHandler = reinterpret_cast<RE::PlayerInputHandler*>(&object);
    // The relay reads only these fields. It never constructs a native event,
    // invokes an event virtual, or accesses the engine's fixed-string pool.
    struct alignas(RE::ThumbstickEvent) StickEventFixture {
        std::uintptr_t vtable{};
        std::uint32_t device{RE::INPUT_DEVICE::kVivePrimary};
        std::uint32_t eventType{static_cast<std::uint32_t>(RE::INPUT_EVENT_TYPE::kThumbstick)};
        std::uintptr_t next{}, userEvent{};
        std::uint32_t idCode{RE::ThumbstickEvent::InputTypes::kRightThumbstick}, pad{};
        float xValue{}, yValue{};
    } event;
    static_assert(sizeof(StickEventFixture) == sizeof(RE::ThumbstickEvent));
    static_assert(offsetof(StickEventFixture, device) == offsetof(RE::ThumbstickEvent, device));
    static_assert(offsetof(StickEventFixture, idCode) == offsetof(RE::ThumbstickEvent, idCode));
    static_assert(offsetof(StickEventFixture, yValue) == offsetof(RE::ThumbstickEvent, yValue));
    expectedStickEvent = reinterpret_cast<RE::ThumbstickEvent*>(&event);
    alignas(void*) std::byte dataStorage[16]{};
    expectedStickData = reinterpret_cast<RE::PlayerControlsData*>(dataStorage);

    auto pulse = [&](float y, unsigned calls, const char* label) {
        event.yValue = y;
        SetLastError(879);
        execute(expectedStickHandler, expectedStickEvent, expectedStickData);
        expect(stickCalls == calls && GetLastError() == 879, label);
    };
    active.store(true);
    stickTraceMenus.protectJump.store(true);
    stickTraceMenus.protectSneak.store(true);
    stickTraceMenus.ownsGameplayInput.store(true);

    const auto tableAddress = reinterpret_cast<std::uintptr_t>(table);
    image = tableAddress - (sneakThumbstickSlot - 0x20);
    pulse(-1.0f, 0, "menu crouch is blocked before a foreign Sneak handler runs");
    stickTraceMenus.ownsGameplayInput.store(false);
    pulse(-1.0f, 0, "held crouch does not leak after menu close");
    pulse(0.0f, 1, "neutral is delivered to the current Sneak handler");
    pulse(-1.0f, 2, "gameplay crouch is restored after neutral");
    stickTraceMenus.ownsGameplayInput.store(true);
    image = tableAddress - (jumpThumbstickSlot - 0x20);
    pulse(0.6f, 3, "non-triggering Jump direction remains forwarded");
    pulse(1.0f, 3, "menu jump is blocked before a foreign Jump handler runs");
    image = 0;
    pulse(1.0f, 4, "other player handlers always keep their current callback");

    active.store(false);
    stickTraceMenus.protectJump.store(false);
    stickTraceMenus.protectSneak.store(false);
    stickTraceMenus.ownsGameplayInput.store(false);
    expect(VirtualFree(code, 0, MEM_RELEASE) != 0, "release stick relay fixture");
}

void testSlots() {
    auto* memory = VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    expect(memory != nullptr, "allocate fixture data");
    image = reinterpret_cast<std::uintptr_t>(memory);
    selector.vtable = 0;
    inventory.vtable = 128;
    magic.vtable = 256;
    magic.process = 512;
    auto* magicAddress = static_cast<unsigned char*>(memory) + magic.process;
    std::memcpy(magicAddress, magicEntry, sizeof(magicEntry));
    slot(magic) = foreign;
    selector.original.store(stock);
    inventory.original.store(stock);
    slot(selector) = stock;
    slot(inventory) = foreign;
    DWORD previous{};
    expect(VirtualProtect(memory, 4096, PAGE_READONLY, &previous) != 0, "protect test page");
    expect(!publishPair(), "foreign second handler refuses pair after first CAS");
    expect(!active && slot(selector) == stock && slot(inventory) == foreign, "rollback preserves foreign owner");
    MEMORY_BASIC_INFORMATION protection{};
    VirtualQuery(memory, &protection, sizeof(protection));
    expect(protection.Protect == PAGE_READONLY, "protection restored after rollback");
    expect(exchangeSlot(inventory, foreign, stock), "reset test owner");
    expect(publishPair() && !active && ownsPair(), "handlers alone do not enable any pause changes");
    active.store(true);
    expect(!publishIndividual<magic>(false) && ownsPair() && slot(magic) == foreign,
           "foreign Magic handler with chaining off leaves Magic stock and the pair owned");
    expect(publishIndividual<magic>(true) && ownsPair() && slot(magic) == &bridge<magic> && magic.original.load() == foreign,
           "chaining wraps the foreign Magic handler and forwards to it");
    expect(exchangeSlot(magic, &bridge<magic>, reinterpret_cast<Process>(magicAddress)), "restore fixture Magic stock slot");
    expect(publishIndividual<magic>(false) && ownsPair(), "publish independent Magic handler");
    expect(ownsTarget<magic>(), "Magic ownership tracks the exact published handler");
    expect(exchangeSlot(magic, &bridge<magic>, foreign) && !ownsTarget<magic>() && ownsPair(),
           "later Magic conflict leaves the accepted pair owned");
    favorites.vtable = 384;
    favorites.process = 640;
    auto* favoritesAddress = static_cast<unsigned char*>(memory) + favorites.process;
    const auto favoritesStock = reinterpret_cast<Process>(favoritesAddress);
    expect(exchangeSlot(favorites, nullptr, favoritesStock), "set Favorites stock slot");
    expect(!publishIndividual<favorites>(true) && ownsPair() && slot(favorites) == favoritesStock,
           "Favorites handler byte mismatch cannot disturb its slot or the pair");
    expect(VirtualProtect(memory, 4096, PAGE_READWRITE, &previous) != 0, "prepare valid Favorites bytes");
    std::memcpy(favoritesAddress, favoritesEntry, sizeof(favoritesEntry));
    expect(VirtualProtect(memory, 4096, PAGE_READONLY, &previous) != 0, "protect Favorites fixture");
    expect(exchangeSlot(favorites, favoritesStock, foreign), "set Favorites foreign handler");
    expect(!publishIndividual<favorites>(false) && ownsPair() && slot(favorites) == foreign,
           "Favorites respects disabled foreign chaining");
    expect(publishIndividual<favorites>(true) && ownsTarget<favorites>() &&
           favorites.original.load() == foreign && ownsPair(), "Favorites chains an existing handler");
    expect(exchangeSlot(favorites, &bridge<favorites>, foreign) && !ownsTarget<favorites>() && ownsPair(),
           "Favorites detects late ownership changes without affecting other menus");
    auto checkIndependent = [&]<Target& target>(std::uintptr_t table, std::uintptr_t entry) {
        target.vtable = table;
        target.process = entry;
        auto* address = static_cast<unsigned char*>(memory) + target.process;
        expect(VirtualProtect(memory, 4096, PAGE_READWRITE, &previous) != 0, "prepare item menu fixture");
        std::memcpy(address, target.entry.data(), target.entry.size());
        slot(target) = reinterpret_cast<Process>(address);
        expect(VirtualProtect(memory, 4096, PAGE_READONLY, &previous) != 0, "protect item menu fixture");
        expect(publishIndividual<target>(false) && ownsTarget<target>() && ownsPair(),
               "item menu publishes independently on matching stock handler");
        expect(exchangeSlot(target, &bridge<target>, foreign) && !ownsTarget<target>() && ownsPair(),
               "item menu detects late ownership changes");
    };
    checkIndependent.template operator()<container>(896, 1024);
    checkIndependent.template operator()<barter>(1152, 1280);
    checkIndependent.template operator()<gift>(1408, 1536);
    // BSFixedString's destructor calls Skyrim's string pool even for null. The fixture
    // constructs only an empty message and leaves its lifetime to this raw storage.
    alignas(RE::UIMessage) std::byte storage[sizeof(RE::UIMessage)]{};
    auto& message = *::new (storage) RE::UIMessage{};
    const auto favoriteResult = bridge<favorites>(nullptr, message);
    expect(favoriteResult == RE::UI_MESSAGE_RESULTS::kIgnore, "Favorites forwards its foreign handler result");
    auto result = slot(inventory)(nullptr, message);
    expect(stockCalls == 1 && result == RE::UI_MESSAGE_RESULTS::kPassOn && GetLastError() == 171,
           "real bridge forwards exactly once with native result and last error");
    expect(exchangeSlot(selector, &bridge<selector>, foreign) && !ownsPair(), "late foreign owner detected");
    paired = false;
    inventory.installed = true;
    expect(ownsTarget<inventory>() && !ownsTarget<selector>(), "Inventory alone only requires its own slot");
    expect(!exchangeSlot(selector, &bridge<selector>, stock) && slot(selector) == foreign,
           "never overwrite a late foreign owner");
    VirtualQuery(memory, &protection, sizeof(protection));
    expect(protection.Protect == PAGE_READONLY, "protection restored on mismatch");
    expect(VirtualFree(memory, 0, MEM_RELEASE) != 0, "release fixture data");
    testCloseCall();
    testHideDispatch();
    testPlayerStickDispatch();
    std::printf("%u Windows slot, close dispatch and forwarding checks passed\n", tests);
}
}
int main() { controllerMenus::testSlots(); }

