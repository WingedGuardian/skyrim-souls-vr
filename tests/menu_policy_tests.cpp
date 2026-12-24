#include "menu_policy.hpp"
#include "controller_focus.hpp"
#include <cstdio>
#include <initializer_list>
#include <cstdlib>

using namespace controllerMenus;
unsigned checks{};
void check(bool condition, const char* description) {
    if (!condition) { std::fprintf(stderr, "Failed: %s\n", description); std::exit(1); }
    ++checks;
}

int main() {
    constexpr auto bookFlags = 0x1389u | onStackBit;
    check(bookCanRelease(bookFlags, 1, true, true), "only ready Book owns last pause");
    check(!bookCanRelease(bookFlags, 1, true, false), "allocated texture alone cannot release Book");
    check(!bookCanRelease(bookFlags, 1, false, true), "missing texture cannot release Book");
    check(!bookCanRelease(bookFlags & ~onStackBit, 1, true, true), "cached Book cannot release");
    check(!bookCanRelease(bookFlags & ~pauseBit, 1, true, true), "already unpaused Book cannot release");
    check(!bookCanRelease(bookFlags, 0, true, true), "missing native pause cannot release");
    check(!bookCanRelease(bookFlags, 2, true, true), "paused parent cannot release");
    check(!bookCanRelease(bookFlags | freezeBits, 1, true, true), "unrecognized Book freeze state cannot release");
    check(!bookCanRequestUpdate(false, false, 1, false, 1), "opening worker cannot spend the Book retry");
    check(!bookCanRequestUpdate(false, true, 1, true, 2), "active jobs defer the Book retry");
    check(!bookCanRequestUpdate(false, true, 0, false, 1), "Book retry waits for the native page resource");
    check(!bookCanRequestUpdate(false, false, 0, true, 2), "Book retry waits for the main thread");
    check(bookCanRequestUpdate(false, true, 0, true, 2), "Book retry can finish page setup after texture allocation");
    check(bookCanRequestUpdate(false, true, 0, false, 2), "native Update can turn a loaded resource into a texture");
    check(!bookCanRequestUpdate(true, true, 0, true, 2), "only one additional Book Update per opening");
    constexpr auto lockFlags = 0x1c1u;
    LockSetup setup;
    check(setup.afterJoin(lockFlags | freezeBits, 1, false) == LockSetupAction::wait,
          "freeze state cannot advance lock placement");
    check(setup.afterJoin(lockFlags, 2, false) == LockSetupAction::wait,
          "a paused parent cannot spend the lock placement frame");
    check(setup.afterJoin(lockFlags & ~onStackBit, 1, true) == LockSetupAction::wait,
          "a cached lock cannot spend the placement frame");
    check(setup.afterJoin(lockFlags, 1, false) == LockSetupAction::wait,
          "first eligible join preserves the native placement frame");
    check(setup.afterJoin(lockFlags, 2, true) == LockSetupAction::wait,
          "an intervening parent pause still prevents release");
    check(setup.afterJoin(lockFlags, 1, true) == LockSetupAction::useNativeSetup,
          "native setup during the frame prevents a redundant Update");
    setup = {};
    check(setup.afterJoin(lockFlags, 1, true) == LockSetupAction::wait,
          "a reopened lock waits even when the models are already loaded");
    check(setup.afterJoin(lockFlags, 1, false) == LockSetupAction::requestUpdate,
          "missing native setup after the placement frame requests the fallback");
    check(lockCanRelease(lockFlags, 1, true, true), "post-setup main-thread Lockpicking Update can release");
    check(!lockCanRelease(lockFlags, 1, false, true), "Lockpicking worker cannot release");
    check(!lockCanRelease(lockFlags, 1, true, false), "Lockpicking startup retains pause");
    check(!lockCanRelease(lockFlags, 2, true, true), "Lockpicking cannot release another menu's pause");
    check(!lockCanRelease(lockFlags & ~onStackBit, 1, true, true), "cached Lockpicking menu cannot release");
    const auto acquired = updateMenuFocus(0, true);
    const auto released = updateMenuFocus(acquired, false);
    check(!menuOwnsBatch(0, 0), "world input belongs to gameplay");
    check(menuOwnsBatch(acquired, released), "close belongs to the menu for the full batch");
    check(menuOwnsBatch(0, released), "opening and closing in one batch still acquires focus");
    check(!menuOwnsBatch(released, released), "fresh world batch has no menu owner");
    check(updateMenuFocus(acquired, true) == acquired, "duplicate notification does not reacquire");
    ControllerResume resume;
    check(resume.button(false, 3, 0x800001u, true, false), "pre-menu gameplay bindings are stock");
    check(resume.stick(false, 0, false), "pre-menu deflected axis reaches gameplay");
    check(resume.stick(false, 0, false), "continuous world walking passes through");
    check(!resume.stick(true, 0, false), "the menu owns a stick sampled during navigation");
    check(!resume.stick(false, 0, false), "pre-menu held axis remains blocked after close");
    check(resume.stick(false, 1, false), "unrelated axis can move independently after close");
    check(resume.stick(false, 0, true), "neutral rearms held axis");
    check(resume.stick(false, 0, false), "rearmed axis resumes gameplay");
    check(!resume.button(true, 3, 0x800001u, true, true), "menu suppresses a completely remapped button");
    check(!resume.button(false, 3, 0x800001u, true, false), "repeat from menu is blocked");
    check(!resume.button(false, 3, 0x800001u, false, false), "release from menu cannot trigger gameplay");
    check(resume.button(false, 3, 0x800001u, true, true), "fresh press after close reaches gameplay");
    check(resume.button(false, 4, 0x800001u, true, false), "unrelated hand forwards even without a fresh-down event");
    check(resume.button(false, 3, 0x800001u, true, false), "a gameplay press can repeat");
    check(resume.button(false, 3, 0x800001u, false, false), "a gameplay press can release");
    check(resume.button(false, 3, 0x800001u, true, false), "new world input is stock after the menu button releases");
    check(!resume.stick(true, 2, false), "post-close deflection can be captured by another menu");
    resume.disconnected(3);
    check(resume.stick(false, 2, false), "disconnect clears stale axes");

    // Controller trace supplied these flags while on the native stack.
    for (const unsigned captured : {0xcc41u, 0x4a5c3u, 0x4a4cbu}) {
        const unsigned offStack = captured & ~onStackBit;
        for (unsigned result : {0u, 2u}) {
            unsigned flags = offStack;
            check(applyShow(flags, 1, result, true, true, true) == Decision::changed, "accepted Show");
            check(flags == (offStack & ~pauseBit), "preserve other flags, including save permission");
            check(applyShow(flags, 1, result, true, true, true) == Decision::alreadyUnpaused, "cached revisit");
        }
        for (unsigned message : {0u, 2u, 3u, 4u, 6u, 7u, 8u, 12u}) {
            unsigned flags = offStack;
            check(applyShow(flags, message, 0, true, true, true) == Decision::forwarded && flags == offStack,
                  "other native messages");
        }
        for (unsigned mask = 0; mask < 7; ++mask) {
            unsigned flags = offStack;
            check(applyShow(flags, 1, 0, mask & 1, mask & 2, mask & 4) == Decision::forwarded && flags == offStack,
                  "wrong route, menu or locks");
        }
        for (unsigned result : {1u, 99u}) {
            unsigned flags = offStack;
            check(applyShow(flags, 1, result, true, true, true) == Decision::ignoredShow && flags == offStack,
                  "refused or unknown native Show result");
        }
        for (unsigned extra : {onStackBit, 0x20u, 0x1000000u}) {
            unsigned flags = offStack | extra;
            check(applyShow(flags, 1, 0, true, true, true) != Decision::changed && flags == (offStack | extra),
                  "preserve an already-open or freeze-frame menu");
        }
    }
    for (unsigned bits = 0; bits < 8; ++bits) {
        bool same = bits & 1, absent = bits & 2, marked = bits & 4;
        auto expected = !same ? CloseAction::forget :
                        (absent && !marked) ? CloseAction::restoreCached : CloseAction::keepWatching;
        check(closeAction(same, absent, marked) == expected, "only restore an owned, off-stack cached object");
    }
    // Replay the observed overlapping parent/child stack and an unrelated pausing dialog.
    unsigned selector = 0xcc01, inventory = 0x4a583, dialog = 0x40013;
    unsigned count = 0;
    auto insert = [&](unsigned& flags, bool target) {
        applyShow(flags, 1, 0, true, target, true);
        count += flags & pauseBit;
        flags |= onStackBit;
    };
    auto remove = [&](unsigned& flags, bool owned = true) {
        count -= flags & pauseBit;
        flags &= ~onStackBit;
        if (closeAction(owned, true, false) == CloseAction::restoreCached) flags |= pauseBit;
    };
    for (unsigned pass = 0; pass < 2; ++pass) {
        insert(selector, true); check(count == 0, "selector");
        insert(inventory, true); check(count == 0, "overlap");
        remove(selector); check(count == 0, "inventory without selector");
        insert(dialog, false); check(count == 1, "unrelated modal still pauses");
        remove(dialog, false); check(count == 0, "modal closed");
        remove(inventory); check(count == 0 && (inventory & pauseBit) && (selector & pauseBit), "return to world and restore cache");
    }
    insert(selector,true); remove(selector); check(count == 0, "cancel selector without a child");
    unsigned magicFlags = 0x4a48b;
    for (unsigned pass = 0; pass < 2; ++pass) {
        insert(selector, true);
        insert(magicFlags, true);
        check(count == 0 && !(magicFlags & pauseBit), "selector-to-magic overlap");
        remove(selector);
        check(count == 0 && (magicFlags & onStackBit), "magic survives selector close");
        remove(magicFlags);
        check(count == 0 && (magicFlags & pauseBit), "magic closes to world and restores cached flag");
    }
    // The verified Favorites constructor initializes 0xa401 before insertion.
    unsigned favoritesFlags = 0xa401;
    for (unsigned pass = 0; pass < 2; ++pass) {
        insert(favoritesFlags, true);
        check(count == 0 && favoritesFlags == 0xa440, "Favorites changes only pause ownership");
        remove(favoritesFlags);
        check(count == 0 && favoritesFlags == 0xa401, "Favorites close restores cached pause state");
    }
    insert(favoritesFlags, false);
    check(count == 1, "disabled Favorites remains paused");
    remove(favoritesFlags, false);
    check(count == 0 && favoritesFlags == 0xa401, "disabled Favorites closes normally");
    // Confirmed native constructor flags for Container, Barter, and Gift.
    unsigned transactionFlags = 0xa489;
    for (unsigned pass = 0; pass < 2; ++pass) {
        insert(transactionFlags, true);
        check(count == 0 && transactionFlags == 0xa4c8, "item menu preserves every non-pause flag");
        remove(transactionFlags);
        check(count == 0 && transactionFlags == 0xa489, "item menu restores its cached pause flag");
    }
    TradeTrace trace;
    TradeSample sample{};
    check(!trace.observe(sample, 0), "closed trade has no samples");
    check(!trace.sampleView(0), "closed trades cannot read the movie");
    trace.begin(1);
    check(trace.sampleView(0) && !trace.sampleView(199), "trade views are spaced by 200 ms");
    for (unsigned i = 1; i < 100; ++i)
        check(trace.sampleView(i * 200), "view samples have an independent budget");
    check(!trace.sampleView(20000), "trade view sampling ends after 100 reads");
    for (unsigned i = 0; i < 4; ++i)
        check(trace.observe(sample, i), "initial movie updates remain comparable");
    check(!trace.observe(sample, 4), "unchanged frames stay quiet");
    sample.movieVisible = 1;
    check(trace.observe(sample, 5), "dialogue reappearing after opening is recorded");
    sample.tradeFocused = 0;
    check(trace.observe(sample, 6), "losing focus alone is recorded");
    sample.speaker = 9;
    check(trace.observe(sample, 7), "speaker switch is recorded");
    check(!trace.observe(sample, 1006) && trace.observe(sample, 1007), "long quiet trade gets a heartbeat");
    for (unsigned i = 0; i < TradeTrace::budget; ++i) {
        sample.inputSuppressed ^= 1;
        trace.observe(sample, 1008 + i);
    }
    check(!trace.observe(sample, 5000), "repeated changes cannot exhaust the session log");
    trace.begin(2);
    check(trace.opening == 2 && trace.sampleView(5001), "a new trade can sample immediately");
    check(trace.observe(sample, 5001), "a new trade gets a fresh sample budget");

    struct Topics { bool menuOpen, shutMenu, closeInProgress; };
    for (bool closing : {false, true}) {
        const Topics topics{true, false, closing};
        check(!tradeDialogueRefusal(topics, 42, true),
              "a matching follower or merchant keeps dialogue suppressed during handoff");
        check(tradeDialogueRefusal(topics, 42, false), "unrelated speaker keeps dialogue");
        check(tradeDialogueRefusal(topics, 0, true), "empty handles cannot establish ownership");
        check(tradeDialogueRefusal(Topics{false, false, closing}, 42, true), "closed topic stays closed");
        check(tradeDialogueRefusal(Topics{true, true, closing}, 42, true), "dialogue shutdown takes precedence");
    }

    for (unsigned switches = 0; switches < 8; ++switches) {
        MenuSettings settings{};
        settings.container = (switches & 1) != 0;
        settings.pickpocket = (switches & 2) != 0;
        settings.followerGear = (switches & 4) != 0;
        for (bool follower : {false, true}) {
            check(containerUnpauses(0, settings, follower) == settings.container, "loot uses ContainerMenu");
            check(containerUnpauses(1, settings, follower) == settings.container, "container theft uses ContainerMenu");
            check(containerUnpauses(2, settings, follower) == settings.pickpocket, "pickpocket has its own switch");
            check(containerUnpauses(3, settings, follower) == (settings.followerGear && follower),
                  "NPC gear needs both its own switch and a verified follower");
            check(!containerUnpauses(255, settings, follower), "unrecognized modes stay stock");
        }
    }
    // Constructor flags from the verified VR handlers.
    for (const unsigned stock : {0x1389u, 0x181u, 0x409u}) {
        unsigned flags = stock;
        for (unsigned pass = 0; pass < 2; ++pass) {
            insert(flags, true);
            check(count == 0 && flags == ((stock & ~pauseBit) | onStackBit), "new menu leaves only pause ownership changed");
            remove(flags);
            check(count == 0 && flags == stock, "new menu restores cached pause state");
        }
        insert(flags, false);
        check(count == 1 && (flags & pauseBit), "disabled new menu stays paused");
        remove(flags, false);
        check(count == 0 && flags == stock, "disabled new menu closes with stock flags");
    }
    check(journalProbeDesktop(L"Default") && journalProbeDesktop(L"CodexVR_7c9"),
          "both test desktops permit the browse experiment");
    check(!journalProbeDesktop(L"Default2") && !journalProbeDesktop(L"CodexVR_") && !journalProbeDesktop(L""),
          "incomplete or unknown desktop refuses probe activation");
    MenuSettings journalDiagnostics{};
    journalDiagnostics.journalInputTrace = true;
    check(!journalDiagnostics.any(), "input trace alone does not request a menu change");
    journalDiagnostics.journalBrowseExperiment = true;
    check(journalDiagnostics.any(), "an explicit browse experiment requests a menu change");
    for (const unsigned result : {0u, 2u}) {
        unsigned flags = journalStockFlags;
        check(observeJournalShow(flags, 1, result, true, true, true, 0, true) == Decision::trackPaused,
              "track Journal Show while the native pause is intact");
        check(flags == journalStockFlags, "Journal starts paused before the actual tab is verified");
    }
    for (const unsigned stock : {journalStockFlags | onStackBit, journalStockFlags | 0x1000000u,
                                 journalStockFlags & ~0x20u, journalStockFlags & ~pauseBit}) {
        unsigned flags = stock;
        check(observeJournalShow(flags, 1, 0, true, true, true, 0, true) == Decision::forwarded && flags == stock,
              "Journal unfamiliar state forwarded unchanged");
    }
    for (unsigned mask = 0; mask < 8; ++mask) {
        unsigned flags = journalStockFlags;
        check(observeJournalShow(flags, 1, 0, mask & 1, mask & 2, mask & 4, mask == 7, true) == Decision::forwarded
                  && flags == journalStockFlags, "Journal requires all ownership checks and no paused parent");
    }
    for (const unsigned result : {0u, 2u}) {
        unsigned flags = journalStockFlags;
        check(observeJournalShow(flags, 1, result, true, true, true, 0, false) == Decision::forwarded
                  && flags == journalStockFlags, "refused tab handoff keeps the stock Journal pause");
    }
    check(journalPage(0) == JournalPage::quests, "read the verified Quests tab");
    check(journalPage(1) == JournalPage::stats, "read the verified Stats tab");
    check(journalPage(2) == JournalPage::system, "read the verified System tab");
    check(journalPage(2.5) == JournalPage::unknown && journalPage(-1) == JournalPage::unknown,
          "unknown tab values cannot be mistaken for Quests");
    check(journalCanRunWorld(JournalPage::quests, true, false), "verified Quests can release the pause");
    check(!journalCanRunWorld(JournalPage::stats, true, false), "Stats keeps the stock pause");
    check(!journalCanRunWorld(JournalPage::system, true, false), "direct System opening keeps the stock pause");
    check(!journalCanRunWorld(JournalPage::unknown, true, false), "uncertain tab keeps the stock pause");
    check(!journalCanRunWorld(JournalPage::quests, false, false), "unknown movie keeps the stock pause");
    check(!journalCanRunWorld(JournalPage::quests, true, true), "return to Quests cannot unpause a busy System page");

    JournalTabs tabs;
    constexpr std::uintptr_t journalOpening = 400;
    constexpr auto leftTab = journalTabKey("Tab Left");
    constexpr auto rightTab = journalTabKey("Tab Right");
    check(leftTab == 0x65 && rightTab == 0x68 && !journalTabKey("Cancel"), "only the confirmed native tab actions replay");
    check(!tabs.post(journalOpening, leftTab, 100), "a closed Journal rejects input");
    tabs.reset(journalOpening);
    check(!tabs.post(journalOpening + 1, leftTab, 100), "an unrelated receiver cannot enqueue");
    check(tabs.post(journalOpening, leftTab, 100) && tabs.post(journalOpening, rightTab, 110),
          "tab presses enter one opening in order");
    check(!tabs.take(journalOpening + 1, 120), "only that Journal can drain the tab presses");
    check(tabs.take(journalOpening, 120) == leftTab && tabs.take(journalOpening, 130) == rightTab,
          "tab presses replay in order");
    for (unsigned i = 0; i < 8; ++i) check(tabs.post(journalOpening, leftTab, 200), "bounded tab input queue");
    check(!tabs.post(journalOpening, rightTab, 201), "full input queue does not evict earlier input");
    unsigned expired{};
    check(!tabs.take(journalOpening, 451, &expired) && expired == 8,
          "stale tab presses expire and are counted without delivery");
    check(tabs.post(journalOpening, leftTab, 452) && tabs.post(journalOpening, rightTab, 454),
          "fresh press accepted after expiration");
    expired = 0;
    check(tabs.take(journalOpening, 703, &expired) == rightTab && expired == 1,
          "expired head is skipped before delivering a fresh press");
    check(tabs.post(journalOpening, leftTab, 800), "reopened sequence accepts input");
    tabs.reset();
    tabs.reset(journalOpening);
    check(!tabs.take(journalOpening, 801), "same cached Journal does not inherit an earlier opening's input");

    unsigned journalFlags = journalStockFlags;
    check(observeJournalShow(journalFlags, 3, 0, true, true, true, 0, true) == Decision::forwarded
              && journalFlags == journalStockFlags, "Journal Hide is forwarded unchanged");
    check(observeJournalShow(journalFlags, 1, 1, true, true, true, 0, true) == Decision::ignoredShow
              && journalFlags == journalStockFlags, "Journal ignored Show is forwarded unchanged");
    DistanceClose distance;
    distance.begin();
    check(!distance.observe(220, 210) && !distance.armed, "remote initial open does not arm");
    check(!distance.observe(210, 0) && !distance.armed, "zero threshold disables auto-close");
    check(!distance.observe(210, 210) && distance.armed, "threshold equality arms without closing");
    check(!distance.observe(-1, 210) && !distance.observe(NAN, 210), "invalid target data does not close");
    check(distance.observe(211, 210), "armed target beyond threshold queues close");
    distance.queue();
    check(!distance.observe(212, 210), "duplicate close blocked while pending");
    distance.begin();
    check(!distance.observe(200, 210) && !distance.observe(221, 210), "reused menu waits for old tag");
    check(!distance.consume(true, 221, 210), "old tagged Hide cannot close a newer opening");
    check(distance.observe(221, 210), "new opening can queue after retired tag");
    distance.queue();
    check(!distance.consume(true, 200, 210), "return to range cancels queued Hide");
    distance.queue();
    check(!distance.consume(false, 221, 210), "wrong menu or retired target cancels queued Hide");
    distance.queue();
    check(distance.consume(true, 221, 210), "current valid opening forwards Hide");
    check(!distance.observe(240, 210) && !distance.consume(true, 240, 210), "one accepted close per opening");
    std::printf("%u policy and handoff checks passed\n", checks);
}

