// Exercises the compiled publication/forwarding implementation with data-only fixture pages.
#include "controller_menus.cpp"
#include <cstdlib>
#include <thread>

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

void testLockModelTrace() {
    std::array<std::byte, 0x40> manager{};
    std::array<std::byte, 0x110> node{};
    const auto store = [](auto& buffer, std::size_t offset, auto value) {
        std::memcpy(buffer.data() + offset, &value, sizeof(value));
    };
    const auto sample = [&]() { return readLockModel(manager.data()); };
    expect(!std::strcmp(sample().state, "no-manager"), "unknown controller is never followed");
    store(manager, 0, image + 0x17f9e08);
    expect(!std::strcmp(sample().state, "no-target"), "missing live target is reported");
    store(manager, 0x38, node.data());
    expect(!std::strcmp(sample().state, "unknown-node"), "unverified target has no transform sample");
    store(node, 0, image + 0x17eec08);
    store(node, 0x30, manager.data());
    store(node, 0xa0, -10.f);
    store(node, 0xa4, 20.f);
    store(node, 0xa8, 30.f);
    store(node, 0xac, 0.5f);
    store(node, 0x10c, 0x20u);
    const auto model = sample();
    expect(!std::strcmp(model.state, "sampled") && model.parent && !model.hidden &&
           model.x == -10 && model.y == 20 && model.z == 30 && model.scale == 0.5f,
           "live node reports parent, VR flags and world transform");
    store(node, 0, image + 0x18eb878);
    store(node, 0x30, std::uintptr_t{});
    store(node, 0x10c, 0x21u);
    store(node, 0xac, 0.f);
    const auto hidden = sample();
    expect(!std::strcmp(hidden.state, "sampled") && !hidden.parent && hidden.hidden && hidden.scale == 0,
           "hidden detached fade node is distinct from unavailable data");
}

void testTradeCloseRetry() {
    PendingTradeClose pending{};
    expect(!pending.ready(10, 100), "no retry without a verified trade open");
    pending = {10, 20, 30, 1100, 100};
    expect(pending.ready(10, 100), "retry starts on the first eligible movie update");
    expect(!pending.ready(10, 124) && pending.ready(10, 125), "busy queues retry at a bounded cadence");
    expect(pending.sameContext(10, 20, 30), "exact same trade, dialogue and actor can retry");
    expect(!pending.sameContext(11, 20, 30) && !pending.sameContext(10, 21, 30) &&
           !pending.sameContext(10, 20, 31), "changed trade, dialogue or actor revokes the retry");
    expect(!pending.ready(10, 1100) && !pending.trade, "retry expires after one second");
    pending = {10, 20, 30, 1100, 100};
    expect(!pending.ready(11, 100) && !pending.trade, "retry is cleared on a different opening");
}

void testTradeDialogueHandler() {
    const auto stockEntry = reinterpret_cast<std::uintptr_t>(&stock);
    expect(qualifyTradeDialogueChain(stockEntry, stockEntry, {}).complete,
           "stock trade close is accepted without foreign chaining");

    constexpr std::uintptr_t firstCode = 128, secondCode = 480, thirdCode = 768, saved = 1024;
    const Range dme[]{{firstCode, dmeDialogueNonShow}, {secondCode, dmeDialogueTail}};
    const Range skip[]{{firstCode, instantSkipDialogueBody}};
    // The third wrapper is a data-only fixture for multi-hop verification.
    constexpr unsigned char fixtureEntryBytes[]{0x12, 0x34};
    constexpr unsigned char fixtureTailBytes[]{0x56, 0x78};
    const Range fixture[]{{firstCode, fixtureEntryBytes}, {thirdCode, fixtureTailBytes}};
    auto* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 3 * 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    expect(memory, "allocate trade dialogue wrapper fixtures");
    const auto base = reinterpret_cast<std::uintptr_t>(memory);
    const TradeDialogueWrapper wrappers[]{
        {base, firstCode, saved, dme}, {base + 4096, firstCode, saved, skip},
        {base + 8192, firstCode, saved, fixture}
    };
    const auto save = [](const TradeDialogueWrapper& wrapper, std::uintptr_t next) {
        std::memcpy(reinterpret_cast<void*>(wrapper.image + wrapper.continuation), &next, sizeof(next));
    };
    for (const auto& wrapper : wrappers)
        for (const auto& range : wrapper.closePath)
            std::memcpy(reinterpret_cast<void*>(wrapper.image + range.rva), range.bytes.data(), range.bytes.size());
    const auto dmeEntry = wrappers[0].image + firstCode;
    const auto skipEntry = wrappers[1].image + firstCode;
    const auto fixtureEntry = wrappers[2].image + firstCode;
    save(wrappers[0], stockEntry);
    save(wrappers[1], dmeEntry);
    save(wrappers[2], skipEntry);
    const auto admit = [&](std::uintptr_t handler) { return qualifyTradeDialogueChain(handler, stockEntry, wrappers); };
    expect(admit(dmeEntry).complete && admit(dmeEntry).depth == 1,
           "Dialogue Movement Enabler still forwards to stock");
    expect(admit(fixtureEntry).complete && admit(fixtureEntry).depth == 3,
           "three verified wrappers can forward to stock");
    expect(!qualifyTradeDialogueChain(fixtureEntry, stockEntry, {}).complete,
           "foreign chaining disabled rejects a known wrapper");
    expect(!admit(skipEntry + 1).complete && admit(skipEntry + 1).stoppedAt == skipEntry + 1,
           "a different entry in a recognized image is refused and reported");
    memory[4096 + firstCode + 0x23] ^= 1;
    expect(!admit(fixtureEntry).complete && admit(fixtureEntry).stoppedAt == skipEntry,
           "modified middle wrapper refuses the whole chain");
    memory[4096 + firstCode + 0x23] ^= 1;
    memory[8192 + thirdCode + 1] ^= 1;
    expect(!admit(fixtureEntry).complete, "a modified wrapper tail refuses the chain");
    memory[8192 + thirdCode + 1] ^= 1;
    save(wrappers[1], stockEntry);
    expect(admit(fixtureEntry).complete && admit(fixtureEntry).depth == 2,
           "verified wrappers may also forward directly to stock");
    save(wrappers[1], fixtureEntry);
    expect(!admit(fixtureEntry).complete, "cycles are refused");
    save(wrappers[1], reinterpret_cast<std::uintptr_t>(&foreign));
    expect(!admit(fixtureEntry).complete && admit(fixtureEntry).stoppedAt == reinterpret_cast<std::uintptr_t>(&foreign),
           "unknown saved handler is refused and reported");
    expect(VirtualFree(memory, 0, MEM_RELEASE) != 0, "release trade dialogue wrapper fixtures");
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

unsigned visibilityCalls{};
bool visibilityDecision{};
const void* expectedDialogueSink{};
const void* expectedDialogueUi{};

const void* expectedDialogueEvent{};
bool testVisibilityPredicate(const void* sink, const void* ui, const void* event) {
    expect(sink == expectedDialogueSink && ui == expectedDialogueUi && event == expectedDialogueEvent,
           "trade relay preserves the event sink, UI and native menu event");
    ++visibilityCalls;
    return visibilityDecision;
}

void testTradeVisibilityRelay() {
    auto* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    expect(memory, "allocate trade branch fixture");
    constexpr unsigned char stub[]{
        0x57, 0x53, 0x48, 0x83, 0xec, 0x28, // save rdi and rbx, reserve native shadow space
        0x49, 0x8b, 0xf9,              // mov rdi, r9 (fixture event)
        0x48, 0x8b, 0xc2,              // mov rax, rdx (fixture UI)
        0x41, 0x83, 0xf8, 0,           // cmp r8d, 0 (fixture pause count)
        0xe9, 107, 0, 0, 0             // jmp relay at +128
    };
    // The stock suppression path receives the displaced strings load in RBX.
    constexpr unsigned char suppressed[]{0x8b, 0xc3, 0x48, 0x83, 0xc4, 0x28, 0x5b, 0x5f, 0xc3};
    constexpr unsigned char restored[]{0x33, 0xc0, 0x48, 0x83, 0xc4, 0x28, 0x5b, 0x5f, 0xc3};
    constexpr std::uintptr_t strings = 0x13572468;
    const auto code = makeTradeVisibilityRelay(reinterpret_cast<std::uintptr_t>(&testVisibilityPredicate),
        reinterpret_cast<std::uintptr_t>(&strings), reinterpret_cast<std::uintptr_t>(memory + 256),
        reinterpret_cast<std::uintptr_t>(memory + 288));
    std::memcpy(memory, stub, sizeof(stub));
    std::memcpy(memory + 128, code.data(), code.size());
    std::memcpy(memory + 256, suppressed, sizeof(suppressed));
    std::memcpy(memory + 288, restored, sizeof(restored));
    DWORD old{};
    expect(VirtualProtect(memory, 4096, PAGE_EXECUTE_READ, &old) != 0 &&
           FlushInstructionCache(GetCurrentProcess(), memory, 4096), "publish executable trade fixture");
    const auto call = reinterpret_cast<unsigned (*)(const void*, const void*, unsigned, const void*)>(memory);
    expectedDialogueSink = memory + 320;
    expectedDialogueUi = memory + 352;
    expectedDialogueEvent = memory + 384;
    visibilityDecision = false;
    expect(call(expectedDialogueSink, expectedDialogueUi, 1, expectedDialogueEvent) == strings && visibilityCalls == 0,
           "a real pause keeps stock suppression and skips the trade decision");
    expect(call(expectedDialogueSink, expectedDialogueUi, 0, expectedDialogueEvent) == 0 && visibilityCalls == 1,
           "a non-trade event takes the stock restore path");
    visibilityDecision = true;
    expect(call(expectedDialogueSink, expectedDialogueUi, 0, expectedDialogueEvent) == strings && visibilityCalls == 2,
           "an owned unpaused trade takes the stock suppression path");
    visibilityDecision = false;
    expect(call(expectedDialogueSink, expectedDialogueUi, 0, expectedDialogueEvent) == 0 && visibilityCalls == 3,
           "when trade loses ownership the next event restores dialogue");
    expect(VirtualFree(memory, 0, MEM_RELEASE) != 0, "release fixture-owned executable page");
}

const void* expectedRefreshMenu{};
unsigned refreshCalls{};

void testRefreshPredicate(const void* menu) {
    expect(menu == expectedRefreshMenu, "topic refresh forwards the saved native Dialogue menu");
    ++refreshCalls;
}

void testTradeRefreshRelay() {
    auto* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    expect(memory, "allocate topic refresh fixture");
    constexpr unsigned char stub[]{
        0x55, 0x48, 0x81, 0xec, 0x80, 0, 0, 0, // push rbp and reserve shadow space
        0x48, 0x8b, 0xec,                      // mov rbp, rsp
        0x48, 0x89, 0x4d, 0x70,                // save the Dialogue menu at [rbp+0x70]
        0xe9, 108, 0, 0, 0                    // jmp relay at +128
    };
    constexpr unsigned char continuation[]{
        0xb8, 42, 0, 0, 0,                    // return a sentinel from the native continuation
        0x48, 0x81, 0xc4, 0x80, 0, 0, 0, 0x5d, 0xc3
    };
    const auto code = makeTradeRefreshRelay(reinterpret_cast<std::uintptr_t>(&testRefreshPredicate),
                                             reinterpret_cast<std::uintptr_t>(memory + 256));
    std::memcpy(memory, stub, sizeof(stub));
    std::memcpy(memory + 128, code.data(), code.size());
    std::memcpy(memory + 256, continuation, sizeof(continuation));
    DWORD old{};
    expect(VirtualProtect(memory, 4096, PAGE_EXECUTE_READ, &old) != 0 &&
           FlushInstructionCache(GetCurrentProcess(), memory, 4096), "publish topic refresh fixture");
    expectedRefreshMenu = memory + 320;
    const auto call = reinterpret_cast<unsigned (*)(const void*)>(memory);
    expect(call(expectedRefreshMenu) == 42 && refreshCalls == 1,
           "topic refresh resumes its native continuation after one helper call");
    expect(VirtualFree(memory, 0, MEM_RELEASE) != 0, "release topic refresh fixture");
}

const void* placementBarterName{};
const void* placementContainerName{};
bool merchantStacked{}, followerStacked{};
unsigned placementCalls{};

bool fakePlacementMenuOpen(const RE::UI*, const RE::BSFixedString* name) {
    ++placementCalls;
    SetLastError(name == placementBarterName ? 103 : 104);
    return (name == placementBarterName && merchantStacked) ||
           (name == placementContainerName && followerStacked);
}

void testFollowerPanelPlacement() {
    constexpr auto size = dialogueInputSuppressionByte + 1;
    auto* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT,
                                                            PAGE_EXECUTE_READWRITE));
    expect(memory != nullptr, "allocate native placement fixture");
    const auto previousImage = image;
    image = reinterpret_cast<std::uintptr_t>(memory);
    auto& mode = *reinterpret_cast<unsigned*>(memory + containerMode);
    auto& suppressed = memory[dialogueInputSuppressionByte];
    alignas(RE::InterfaceStrings) std::array<std::byte, sizeof(RE::InterfaceStrings)> names{};
    const auto* strings = reinterpret_cast<const RE::InterfaceStrings*>(names.data());
    *reinterpret_cast<const RE::InterfaceStrings**>(memory + dialogueStringsGlobal) = strings;
    placementBarterName = &strings->barterMenu;
    placementContainerName = &strings->containerMenu;

    auto& trampoline = SKSE::GetTrampoline();
    trampoline.set_trampoline(memory + 0x1000, 128);
    for (const auto& range : followerPanelPlacementRanges)
        std::memcpy(memory + range.rva, range.bytes.data(), range.bytes.size());
    const auto patch = memory + tradePlacementWord;
    const auto check = patch[6];
    patch[6] ^= 1;
    expect(!installFollowerPanelPlacement() && patch[6] != check, "changed placement site refuses publication");
    patch[6] = check;
    expect(installFollowerPanelPlacement() && patch[0] == 1 && patch[1] == 0xe8 &&
           patch[6] == 0x84 && patch[7] == 0xc0, "only the placement query is redirected");

    // Native query stand-in, placed after the code fingerprint is checked.
    const std::array<unsigned char, 6> jump{0xff, 0x25, 0, 0, 0, 0};
    const auto fn = reinterpret_cast<std::uintptr_t>(&fakePlacementMenuOpen);
    std::memcpy(memory + nativeIsMenuOpen, jump.data(), jump.size());
    std::memcpy(memory + nativeIsMenuOpen + jump.size(), &fn, sizeof(fn));
    expect(FlushInstructionCache(GetCurrentProcess(), memory + nativeIsMenuOpen, 14) != 0,
           "publish menu query fixture");
    const auto* suppliedUi = reinterpret_cast<const RE::UI*>(memory + 0x2000);
    registeredUi = const_cast<RE::UI*>(suppliedUi);
    const auto priorClose = closePatch;
    closePatch = 0;
    slot(container) = &bridge<container>;
    container.installed = true;
    followerOpeningIdentity.store(1);
    active.store(true);
    nativeTradeArmed.store(true);
    mode = 3;
    suppressed = 1;

    const auto query = [&](bool expected, unsigned calls, const char* label) {
        placementCalls = 0;
        const bool result = keepTradePanelPlaced(suppliedUi, &strings->barterMenu);
        expect(result == expected && placementCalls == calls && GetLastError() == 103, label);
    };
    merchantStacked = true;
    query(true, 1, "merchant retains its original placement decision");
    merchantStacked = false;
    followerStacked = true;
    query(true, 2, "verified active gear exchange takes the merchant placement exception");
    suppressed = 0;
    query(false, 1, "open dialogue without suppression keeps the native placement rule");
    suppressed = 1;
    mode = 0;
    query(false, 1, "ordinary containers stay on the native route");
    mode = 3;
    followerStacked = false;
    query(false, 2, "a stale identity cannot keep a closed container anchored");
    followerStacked = true;
    slot(container) = foreign;
    query(false, 1, "foreign ownership preserves native placement");
    slot(container) = &bridge<container>;
    followerOpeningIdentity.store(0);
    query(false, 1, "closed follower restores the native placement rule");

    container.installed = false;
    active.store(false);
    nativeTradeArmed.store(false);
    closePatch = priorClose;
    registeredUi = nullptr;
    image = previousImage;
    expect(VirtualFree(memory, 0, MEM_RELEASE) != 0, "release placement fixture");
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

struct ControllerEventFixture {
    std::uintptr_t vtable{};
    std::uint32_t device{3}, type{static_cast<std::uint32_t>(RE::INPUT_EVENT_TYPE::kButton)};
    InputEvent* next{};
    std::uintptr_t userEvent{};
    std::uint32_t code{0x800001}, pad{};
    float x{}, y{}, value{1}, held{};

    InputEvent* event() noexcept { return reinterpret_cast<InputEvent*>(this); }
};
static_assert(offsetof(ControllerEventFixture, code) == 0x20);
static_assert(offsetof(ControllerEventFixture, x) == 0x28);
static_assert(offsetof(ControllerEventFixture, value) == 0x30);

bool fixtureHasId(const RE::InputEvent*) { return true; }

void testFollowerTraceSamples() {
    const std::uintptr_t eventTable[]{0, reinterpret_cast<std::uintptr_t>(&fixtureHasId)};
    const auto vtable = reinterpret_cast<std::uintptr_t>(eventTable);
    ControllerEventFixture button, stick;
    button.vtable = stick.vtable = vtable;
    button.next = stick.event();
    stick.type = static_cast<unsigned>(RE::INPUT_EVENT_TYPE::kThumbstick);
    stick.code = RE::ThumbstickEvent::InputTypes::kLeftThumbstick;
    button.held = 1;
    auto samples = sampleTradeInput(button.event(), FollowerInputState::dialogueAndTrade, 1000, 2).samples;
    expect(!samples[0].event && !samples[1].event, "follower trace ignores repeats and neutral axes");
    button.held = 0;
    stick.x = -0.75f;
    expect(controllerOnlyBatch(button.event()), "verified controller-only batch can bypass dialogue remap");
    button.device = 0;
    expect(!controllerOnlyBatch(button.event()), "mixed keyboard and controller batch preserves dialogue remap");
    button.device = 3;
    stick.next = button.event();
    expect(!controllerOnlyBatch(button.event()), "malformed cyclic input retains stock routing");
    stick.next = nullptr;
    samples = sampleTradeInput(button.event(), FollowerInputState::dialogueAndTrade, 1000, 2).samples;
    expect(samples[0].event == button.event() && samples[0].id == button.code &&
           samples[1].event == stick.event() && samples[1].id == stick.code,
           "follower trace samples fresh buttons and signed stick deflection");
    samples = sampleTradeInput(button.event(), FollowerInputState::dialogueAndTrade, 1200, 2).samples;
    expect(!samples[0].event && !samples[1].event, "follower overlap sampling is rate limited");
    samples = sampleTradeInput(button.event(), FollowerInputState::trade, 1200, 2).samples;
    expect(samples[0].event == button.event() && samples[1].event == stick.event(),
           "trade after dialogue closes has its own sampling budget");

    ControllerEventFixture right = stick;
    right.code = RE::ThumbstickEvent::InputTypes::kRightThumbstick;
    right.x = 0;
    right.y = 0.9f;
    stick.next = right.event();
    ControllerEventFixture other = stick;
    other.code = 99;
    other.next = stick.event();
    other.x = 0.5f;
    const auto merchant = sampleTradeInput(other.event(), FollowerInputState::closed, 1200, 3);
    expect(merchant.opening == 3 && merchant.tick == 1200 && merchant.samples[1].x == -0.75f &&
           merchant.samples[2].y == 0.9f && merchant.direction == -1,
           "both merchant sticks survive a single poll with unavailable native direction");
    const auto follower = sampleTradeInput(stick.event(), FollowerInputState::trade, 1200, 2);
    expect(!follower.samples[1].event && follower.samples[2].event == right.event(),
           "a busy left stick cannot exhaust the right stick or merchant budget");
}

void testTradeNodeYaw() {
    std::array<std::byte, 0x110> node{};
    const void* slot = nullptr;
    expect(std::isnan(tradeNodeYaw(nullptr)) && std::isnan(tradeNodeYaw(&slot)),
           "missing VR nodes have unknown yaw");
    slot = node.data();
    expect(std::isnan(tradeNodeYaw(&slot)), "vertical or degenerate forward axis has unknown yaw");
    RE::NiMatrix3 rotation;
    const auto yaw = [&] {
        std::memcpy(node.data() + 0x7c, &rotation, sizeof(rotation));
        return tradeNodeYaw(&slot);
    };
    expect(yaw() == 0, "forward-facing UI has zero yaw");
    rotation.entry[1][1] = 0;
    rotation.entry[0][1] = -1;
    expect(std::abs(yaw() + 90) < 0.01, "UI yaw preserves turn direction");
    rotation.entry[0][1] = std::numeric_limits<float>::infinity();
    expect(std::isnan(yaw()), "invalid transforms do not resemble turns");
}

unsigned focusMenuCalls{}, focusGameplayCalls{}, focusMarks{}, focusReleases{}, foreignBatches{};
bool menuFirst{}, closeDuringDelivery{}, nativeAdmitsGameplay{true}, skipPlayerListener{};
void* fixtureControls{};
InputEvent* fixtureEvent{};

void fakeFocusedGameplay(void* controls, InputEvent* event) {
    expect(controls == fixtureControls && event == fixtureEvent, "gameplay receives original engine arguments");
    expect(GetLastError() == 810, "forwarding preserves input last error");
    ++focusGameplayCalls;
}
void fakeMarkHeld(void* controls) {
    expect(controls == fixtureControls, "native held marker receives current controls");
    ++focusMarks;
    SetLastError(811);
}
void fakeForceRelease(void* controls) {
    expect(controls == fixtureControls && focusMarks == focusReleases + 1, "native held cleanup follows its mark");
    ++focusReleases;
}
bool fakeInputAdmission(void* controls) {
    expect(controls == fixtureControls && GetLastError() == 810, "stock admission keeps its control and error arguments");
    return nativeAdmitsGameplay;
}
RE::BSEventNotifyControl fakeMenuListener(void*, InputEvent* const* events, RE::BSTEventSource<InputEvent*>*) {
    expect(events && *events == fixtureEvent, "menu receives the original input list");
    ++focusMenuCalls;
    if (closeDuringDelivery)
        controllerFocus.store(updateMenuFocus(controllerFocus.load(), false));
    return RE::BSEventNotifyControl::kContinue;
}

RE::BSEventNotifyControl fakeStockMenuInput(void*, InputEvent* const* events, RE::BSTEventSource<InputEvent*>*) {
    expect(events && *events == fixtureEvent, "trade copies neither the physical event nor the batch pointer");
    return RE::BSEventNotifyControl::kContinue;
}

RE::BSEventNotifyControl fakeDialogueMenuInput(void*, InputEvent* const*, RE::BSTEventSource<InputEvent*>*) {
    return RE::BSEventNotifyControl::kStop;
}

void testDialogueTradeHandoff(ControllerEventFixture& button) {
    using Return = RE::BSEventNotifyControl;
    auto saved = reinterpret_cast<MenuInput>(image + menuInputNative);
    dialogueContinuation = &saved;
    originalMenuInput.store(&fakeDialogueMenuInput);
    dialogueTradeInstalled = true;
    fixtureEvent = button.event();
    followerTradeOwnsContext.store(true);
    expect(deliverMenuInput(nullptr, &fixtureEvent, nullptr, false) == Return::kStop,
           "input outside the native batch keeps the dialogue handler");
    {
        expect(deliverMenuInput(nullptr, &fixtureEvent, nullptr, true) == Return::kContinue,
               "owned follower trade routes physical controls to the native menu handler");
        dialogueTradeInstalled = false;
        expect(deliverMenuInput(nullptr, &fixtureEvent, nullptr, true) == Return::kStop,
               "partial publication remains forwarding-only");
        dialogueTradeInstalled = true;
        button.device = 0;
        expect(deliverMenuInput(nullptr, &fixtureEvent, nullptr, true) == Return::kStop,
               "keyboard events reach the original dialogue handler");
        button.device = 3;
        followerTradeOwnsContext.store(false);
        expect(deliverMenuInput(nullptr, &fixtureEvent, nullptr, true) == Return::kStop,
               "ordinary dialogue keeps its input handling");
        const std::uintptr_t eventTable[]{0, reinterpret_cast<std::uintptr_t>(&fixtureHasId)};
        ControllerEventFixture axis;
        axis.vtable = reinterpret_cast<std::uintptr_t>(eventTable);
        axis.code = RE::ThumbstickEvent::InputTypes::kLeftThumbstick;
        axis.type = static_cast<unsigned>(RE::INPUT_EVENT_TYPE::kThumbstick);
        axis.y = -0.75f;
        fixtureEvent = axis.event();
        HANDLE reader{};
        const auto previousLog = logHandle;
        expect(CreatePipe(&reader, &logHandle, nullptr, 0), "capture trade diagnostics");
        tradeStateDiagnostics = true;
        tradeInputOpening.store(4);
        followerTradeOwnsContext.store(true);
        expect(deliverMenuInput(nullptr, &fixtureEvent, nullptr, true) == Return::kContinue,
               "tracing preserves follower handoff");
        tradeInputOpening.store(5);
        followerTradeOwnsContext.store(false);
        expect(deliverMenuInput(nullptr, &fixtureEvent, nullptr, true) == Return::kStop,
               "tracing preserves merchant handler result");
        tradeInputOpening.store(0);
        tradeStateDiagnostics = false;
        CloseHandle(logHandle);
        logHandle = previousLog;
        char lines[1024]{};
        DWORD length{};
        expect(ReadFile(reader, lines, sizeof(lines) - 1, &length, nullptr) && length,
               "input trace reached the log");
        CloseHandle(reader);
        expect(std::strstr(lines, "Follower input") && std::strstr(lines, "Merchant input") &&
               std::strstr(lines, "opening=4 exitOpening=4 route=bypass axes=0.000,-0.750->0.000,-0.750") &&
               std::strstr(lines, "opening=5 exitOpening=5 route=chain"),
               "logs distinguish the actual routes and retain signed input across dispatch");
        fixtureEvent = button.event();
        followerTradeOwnsContext.store(true);
        saved = &fakeDialogueMenuInput;
        expect(deliverMenuInput(nullptr, &fixtureEvent, nullptr, true) == Return::kStop,
               "late downstream change keeps forwarding through the original hook");
    }
    followerTradeOwnsContext.store(false);
    dialogueTradeInstalled = false;
    originalMenuInput.store(nullptr);
    dialogueContinuation = nullptr;
}

void testControllerFocusDispatch() {
    const auto oldImage = image;
    constexpr std::uintptr_t sharedCall = 0xc51a61;
    constexpr auto imageSize = menuInputSlot + 4096;
    auto* memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, imageSize,
        MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    expect(memory != nullptr, "allocate the native listener and poll fixtures");
    image = reinterpret_cast<std::uintptr_t>(memory);
    const auto writeRanges = [memory](std::span<const Range> ranges) {
        for (const auto& range : ranges)
            std::memcpy(memory + range.rva, range.bytes.data(), range.bytes.size());
    };
    writeRanges(stickOwnershipRanges);
    writeRanges(controllerFocusRanges);
    std::memcpy(memory + menuInputNative, traceCode8d3bf0, sizeof(traceCode8d3bf0));
    constexpr InputWord foreignDispatch{0xe8, 0x56, 0x34, 0x12, 0, 0x48, 0x8b, 0x0d};
    // The first five bytes are another mod's CALL. The last three are stock.
    std::memcpy(memory + sharedCall, foreignDispatch.data(), foreignDispatch.size());
    auto& listener = *reinterpret_cast<MenuInput*>(memory + menuInputSlot);
    listener = &fakeMenuListener;

    auto& trampoline = SKSE::GetTrampoline();
    auto* relays = memory + 0x1000;
    trampoline.set_trampoline(relays, 512);
    expect(installControllerPriority(true), "publish against stock ranges and forward an existing menu listener");
    expect(std::memcmp(memory + sharedCall, foreignDispatch.data(), foreignDispatch.size()) == 0,
           "the shared dispatch call and its foreign target bytes remain intact");
    expect(std::memcmp(memory + 0xc52bc0, traceCodec52bc0, sizeof(traceCodec52bc0)) == 0,
           "the native dispatcher code remains intact");

    const std::pair<std::uintptr_t, std::uintptr_t> stubs[]{
        {menuInputNative, reinterpret_cast<std::uintptr_t>(&fakeStockMenuInput)},
        {playerInputAdmission, reinterpret_cast<std::uintptr_t>(&fakeInputAdmission)},
        {playerInputDispatch, reinterpret_cast<std::uintptr_t>(&fakeFocusedGameplay)},
        {markHeldControls, reinterpret_cast<std::uintptr_t>(&fakeMarkHeld)},
        {releaseHeldControls, reinterpret_cast<std::uintptr_t>(&fakeForceRelease)},
    };
    for (const auto& [rva, target] : stubs) {
        constexpr unsigned char indirectJump[]{0xff, 0x25, 0, 0, 0, 0};
        std::memcpy(memory + rva, indirectJump, sizeof(indirectJump));
        std::memcpy(memory + rva + sizeof(indirectJump), &target, sizeof(target));
    }
    // The real queue-clear and menu-listener return addresses exercise the native caller checks.
    constexpr unsigned char enter[]{0x48, 0x83, 0xec, 0x28};
    constexpr unsigned char leave[]{0x48, 0x83, 0xc4, 0x28, 0xc3};
    std::memcpy(memory + inputQueueClearReturn - 5 - sizeof(enter), enter, sizeof(enter));
    std::memcpy(memory + inputQueueClearReturn, leave, sizeof(leave));
    constexpr unsigned char callR9[]{0x41, 0xff, 0xd1};
    std::memcpy(memory + inputListenerReturn - sizeof(callR9) - sizeof(enter), enter, sizeof(enter));
    std::memcpy(memory + inputListenerReturn - sizeof(callR9), callR9, sizeof(callR9));
    std::memcpy(memory + inputListenerReturn, leave, sizeof(leave));
    expect(FlushInstructionCache(GetCurrentProcess(), memory, imageSize) != 0, "flush executable fixture");
    const auto clear = reinterpret_cast<ClearInputQueue>(memory + inputQueueClearReturn - 5 - sizeof(enter));
    using EngineMenuCall = RE::BSEventNotifyControl (*)(void*, InputEvent* const*,
        RE::BSTEventSource<InputEvent*>*, MenuInput);
    const auto dispatchMenu = reinterpret_cast<EngineMenuCall>(
        memory + inputListenerReturn - sizeof(callR9) - sizeof(enter));

    ControllerEventFixture button;
    ControllerEventFixture axis;
    axis.type = static_cast<std::uint32_t>(RE::INPUT_EVENT_TYPE::kThumbstick);
    axis.code = RE::ThumbstickEvent::InputTypes::kRightThumbstick;
    axis.x = 1;
    std::array<unsigned char, 0xa8> controls{};
    fixtureControls = controls.data();
    active.store(true);
    controllerPriorityInstalled.store(true);
    std::array<unsigned char, 0x580> queue{};
    const auto poll = [&] {
        ++foreignBatches;
        SetLastError(810);
        if (menuFirst) dispatchMenu(nullptr, &fixtureEvent, nullptr, listener);
        if (!skipPlayerListener && admitPlayerInput(fixtureControls) && fixtureEvent)
            dispatchPlayerInput(fixtureControls, fixtureEvent);
        if (!menuFirst) dispatchMenu(nullptr, &fixtureEvent, nullptr, listener);
        queue.fill(0xa5);
        clear(queue.data());
        expect(!menuOwnedInputPoll && queue[4] == 0 && queue[0x577] == 0 &&
               queue[0x57f] == 0 && queue[3] == 0xa5 && queue[0x56f] == 0xa5,
               "native queue reset retires input ownership and preserves stock write boundaries");
    };
    const auto deliver = [&](ControllerEventFixture& payload, unsigned calls, const char* reason) {
        fixtureEvent = payload.event();
        poll();
        expect(focusGameplayCalls == calls, reason);
    };
    unsigned calls{};
    for (bool first : {true, false}) {
        menuFirst = first;
        controllerFocus.store(updateMenuFocus(controllerFocus.load(), true));
        closeDuringDelivery = true;
        deliver(button, calls, "remapped close stays menu-owned in either listener order");
        expect(!hasMenuFocus(controllerFocus.load()), "the movie received its close command");
        closeDuringDelivery = false;
        button.held = 1;
        deliver(button, calls, "menu button repeat cannot leak into gameplay");
        button.value = 0;
        deliver(button, calls, "release of an undelivered press stays out of gameplay");
        button.value = 1;
        button.held = 0;
        deliver(button, ++calls, "fresh press restores the original gameplay binding");
    }

    controllerFocus.store(updateMenuFocus(controllerFocus.load(), true));
    nativeAdmitsGameplay = false;
    deliver(axis, calls, "a stock-paused receive still records the menu axis");
    nativeAdmitsGameplay = true;
    controllerFocus.store(updateMenuFocus(controllerFocus.load(), false));
    deliver(axis, calls, "held horizontal axis remains suppressed after menu closure");
    axis.x = 0;
    deliver(axis, ++calls, "neutral forwards once and restores this axis");
    axis.y = -1;
    deliver(axis, ++calls, "independent movement resumes after neutral");
    expect(focusMarks == 3 && focusReleases == 3 && focusMenuCalls == 12,
           "one native held release per takeover and full menu delivery");

    controllerFocus.store(updateMenuFocus(controllerFocus.load(), true));
    controls[0xa0] = 1;
    deliver(button, calls, "ownership blocks input during a reentrant native dispatch");
    expect(focusMarks == 3, "held cleanup waits for the native handler iteration to finish");
    controls[0xa0] = 0;
    deliver(button, calls, "menu still owns input when deferred held cleanup runs");
    expect(focusMarks == 4 && focusReleases == 4, "held cleanup completes at the next idle dispatch");

    controllerFocus.store(updateMenuFocus(controllerFocus.load(), false));
    controllerFocus.store(updateMenuFocus(controllerFocus.load(), true));
    fixtureEvent = nullptr;
    poll();
    expect(focusMarks == 5 && focusReleases == 5 && focusGameplayCalls == calls,
           "held cleanup runs when the newly focused menu has no new input events");
    expect(foreignBatches == focusMenuCalls && foreignBatches == 15,
           "existing input chain receives every batch including the focused close");

    // A menu can come and go between polls. Its old generation must never
    // force-release the player's controls on a later world-only batch.
    controllerFocus.store(updateMenuFocus(controllerFocus.load(), false));
    controllerFocus.store(updateMenuFocus(controllerFocus.load(), true));
    controllerFocus.store(updateMenuFocus(controllerFocus.load(), false));
    button.value = 0;
    deliver(button, calls, "release the button held during the preceding menu");
    button.value = 1;
    button.code += 1;
    button.held = 0.25f;
    deliver(button, ++calls, "unrelated held world button forwards after a menu");
    deliver(axis, ++calls, "world movement forwards immediately on an unclaimed axis");
    expect(focusReleases == 5, "closed menu cannot force-release controls during walking");
    controllerFocus.store(updateMenuFocus(controllerFocus.load(), true));

    // A listener can stop delivery before gameplay. The next poll must still
    // accept a new press using the exact same native event storage.
    menuFirst = closeDuringDelivery = skipPlayerListener = true;
    deliver(button, calls, "no gameplay listener on the closing poll");
    skipPlayerListener = closeDuringDelivery = false;
    button.held = 0;
    deliver(button, ++calls, "fresh world press on reused event storage reaches gameplay");
    for (int i = 0; i < 120; ++i)
        deliver(axis, ++calls, "continuous unclaimed walking goes straight through");
    expect(focusReleases == 5, "world-only walking issues zero forced releases");

    // Skyrim can schedule one poll on a different worker from the preceding poll.
    const auto workerPoll = [&] { std::thread(poll).join(); };
    controllerFocus.store(updateMenuFocus(controllerFocus.load(), true));
    axis.device = 6;
    axis.code = RE::ThumbstickEvent::InputTypes::kLeftThumbstick;
    axis.y = 1;
    fixtureEvent = axis.event();
    workerPoll();
    workerPoll();
    expect(focusGameplayCalls == calls && focusReleases == 6,
           "two input workers share one native release for a menu opening");

    fixtureEvent = button.event();
    workerPoll();
    controllerFocus.store(updateMenuFocus(controllerFocus.load(), false));
    button.held = 1;
    workerPoll();
    expect(focusGameplayCalls == calls, "menu button repeat stays blocked on a different worker");
    button.value = 0;
    workerPoll();
    expect(focusGameplayCalls == calls, "another worker consumes the menu button release");
    button.value = 1;
    button.held = 0;
    workerPoll();
    expect(focusGameplayCalls == ++calls, "a fresh button press reaches gameplay on any worker");

    fixtureEvent = axis.event();
    workerPoll();
    expect(focusGameplayCalls == calls, "the menu-held stick stays blocked after changing workers");
    axis.y = 0;
    workerPoll();
    expect(focusGameplayCalls == ++calls, "neutral received on one worker rearms the stick");
    axis.y = 1;
    workerPoll();
    expect(focusGameplayCalls == ++calls, "another worker forwards that stick immediately after neutral");
    deliver(axis, ++calls, "the original worker agrees and forwards the same deflection");
    expect(focusReleases == 6 && !controllerResumePending.load(),
           "after recentering no worker can release controls or suspend the walking stick");

    controllerFocus.store(updateMenuFocus(controllerFocus.load(), true));
    testDialogueTradeHandoff(button);
    controllerPriorityInstalled.store(false);
    originalMenuInput.store(nullptr);
    originalInputQueueClear.store(nullptr);
    trampoline.set_trampoline(nullptr, 0);
    controllerFocus.store(0);
    releasedFocusGeneration = 0;
    controllerResume = {};
    controllerResumePending.store(false);
    active.store(false);
    expect(VirtualFree(memory, 0, MEM_RELEASE) != 0, "release stock input fixtures");
    image = oldImage;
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
    testTradeDialogueHandler();
    testTradeCloseRetry();
    testLockModelTrace();
    testTradeVisibilityRelay();
    testTradeRefreshRelay();
    testCloseCall();
    testHideDispatch();
    testFollowerTraceSamples();
    testControllerFocusDispatch();
    testTradeNodeYaw();
    testFollowerPanelPlacement();
    std::printf("%u Windows slot, close dispatch and forwarding checks passed\n", tests);
}
}
int main() { controllerMenus::testSlots(); }

