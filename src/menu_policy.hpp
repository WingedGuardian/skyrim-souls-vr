#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace controllerMenus {
struct MenuSettings {
    bool selector{}, inventory{}, magic{}, favorites{};
    bool container{}, barter{}, gift{}, pickpocket{};
    bool book{}, lockpicking{}, training{}, followerGear{};
    bool journalBrowseExperiment{}, journalInputTrace{}, menuDiagnostics{};
    bool menuControllerPriority{}, bookDeferredUnpause{}, nativeTradeDialogue{};
    float autoCloseDistance{3.0f};

    constexpr bool any() const noexcept {
        return selector || inventory || magic || favorites || container || barter || gift || pickpocket ||
               book || lockpicking || training || followerGear || journalBrowseExperiment;
    }
};

constexpr bool containerUnpauses(std::uint32_t mode, const MenuSettings& settings, bool verifiedFollower) noexcept {
    switch (mode) {
    case 0: // loot
    case 1: // steal from a container
        return settings.container;
    case 2: // pickpocket
        return settings.pickpocket;
    case 3: // NPC inventory exchange
        return settings.followerGear && verifiedFollower;
    default:
        return false;
    }
}

struct DistanceClose {
    std::uint64_t opening{};
    std::uint64_t pending{};
    bool armed{};
    bool sent{};

    void begin() noexcept {
        if (++opening == 0) ++opening;
        armed = sent = false;
    }

    bool outOfRange(double distance, double limit) const noexcept {
        return std::isfinite(distance) && distance >= 0 && limit > 0 && distance > limit;
    }

    bool observe(double distance, double limit) noexcept {
        if (limit <= 0 || !std::isfinite(distance) || distance < 0) return false;
        if (distance <= limit) armed = true;
        return armed && !sent && !pending && outOfRange(distance, limit);
    }

    void queue() noexcept { pending = opening; }

    bool consume(bool current, double distance, double limit) noexcept {
        const bool accept = pending && pending == opening && current && outOfRange(distance, limit);
        pending = 0;
        sent = sent || accept;
        return accept;
    }
};

enum class CloseAction { forget, keepWatching, restoreCached };
constexpr CloseAction closeAction(bool cacheOwnsOpenedMenu, bool offStack, bool stackFlag) noexcept {
    if (!cacheOwnsOpenedMenu) return CloseAction::forget;
    if (!offStack || stackFlag) return CloseAction::keepWatching;
    return CloseAction::restoreCached;
}

// Read at the end of a trade movie update. A missing movie has unknown visibility.
struct TradeSample {
    unsigned pauses{}, flags{}, inputSuppressed{}, topicOpen{}, speaker{}, target{}, followerRemap{};
    int movieVisible{-1}, tradeFocused{-1};
    bool operator==(const TradeSample&) const = default;
};

struct TradeTrace {
    TradeSample last{};
    std::uint64_t lastTick{};
    unsigned remaining{};
    static constexpr unsigned budget = 128;

    unsigned opening{}, views{};
    std::uint64_t nextView{};

    void begin(unsigned id) noexcept {
        *this = {};
        opening = id;
        remaining = budget;
    }

    // List navigation and head motion should never consume dialogue heartbeats.
    bool sampleView(std::uint64_t tick) noexcept {
        if (!opening || views >= 100 || tick < nextView) return false;
        ++views;
        nextView = tick + 200;
        return true;
    }

    bool observe(const TradeSample& sample, std::uint64_t tick) noexcept {
        if (!remaining) return false;
        // Preserve the first four samples for comparisons with earlier logs.
        if (remaining <= budget - 4 && sample == last && tick - lastTick < 1000) return false;
        --remaining;
        last = sample;
        lastTick = tick;
        return true;
    }
};

// Both follower and merchant handoffs can set closeInProgress while dialogue
// remains interactive. Only shutMenu signals an actual shutdown here.
constexpr const char* tradeDialogueRefusal(const auto& topics, unsigned speaker, bool matchingSpeaker) noexcept {
    if (!topics.menuOpen) return "topic-not-open";
    if (topics.shutMenu) return "dialogue-shutting";
    if (!speaker) return "no-speaker";
    return matchingSpeaker ? nullptr : "speaker-mismatch";
}

enum class Decision { changed, alreadyUnpaused, forwarded, ignoredShow, onStack, freezeFrame, trackPaused };
constexpr std::uint32_t pauseBit = 1, onStackBit = 0x40, freezeBits = 0x20 | 0x1000000;

constexpr bool initializedMenuCanRelease(std::uint32_t flags, std::uint32_t pauses, bool ready) noexcept {
    return ready && pauses == 1 &&
           (flags & (pauseBit | onStackBit | freezeBits)) == (pauseBit | onStackBit);
}

constexpr bool bookCanRelease(std::uint32_t flags, std::uint32_t pauses, bool pageTexture, bool pageSetup) noexcept {
    return initializedMenuCanRelease(flags, pauses, pageTexture && pageSetup);
}

constexpr bool bookCanRequestUpdate(bool requested, bool nativeMainThread, int jobs, bool pageTexture,
                                    std::uint32_t loadState) noexcept {
    // State 2 lets the native Update create the page texture if the movie has not seen it yet.
    return !requested && nativeMainThread && jobs == 0 && (pageTexture || loadState == 2);
}

enum class LockSetupAction { wait, useNativeSetup, requestUpdate };

struct LockSetup {
    bool sawFrame{};

    // The first join can still see the previous menu's VR placement. Leave
    // the lock paused through one frame before deciding whether setup is needed.
    constexpr LockSetupAction afterJoin(std::uint32_t flags, std::uint32_t pauses, bool initialized) noexcept {
        if (!initializedMenuCanRelease(flags, pauses, true)) return LockSetupAction::wait;
        if (!sawFrame) {
            sawFrame = true;
            return LockSetupAction::wait;
        }
        return initialized ? LockSetupAction::useNativeSetup : LockSetupAction::requestUpdate;
    }
};

constexpr bool lockCanRelease(std::uint32_t flags, std::uint32_t pauses, bool nativeMainThread,
                              bool initialized) noexcept {
    return initializedMenuCanRelease(flags, pauses, nativeMainThread && initialized);
}

constexpr Decision applyShow(std::uint32_t& flags, unsigned message, unsigned result,
                             bool stockInsertion, bool matchesMenu, bool ownsLocks) noexcept {
    if (!stockInsertion || !matchesMenu || !ownsLocks || message != 1)
        return Decision::forwarded;
    if (result != 0 && result != 2) return Decision::ignoredShow;
    if (flags & onStackBit) return Decision::onStack;
    if (flags & freezeBits) return Decision::freezeFrame;
    if (!(flags & pauseBit)) return Decision::alreadyUnpaused;
    flags &= ~pauseBit;
    return Decision::changed;
}

constexpr unsigned journalTabKey(std::string_view action) noexcept {
    if (action == "Tab Left") return 0x65;
    if (action == "Tab Right") return 0x68;
    return 0;
}

struct JournalTabs {
    struct Tap {
        unsigned key;
        std::uint64_t at;
    };
    std::array<Tap, 8> taps{};
    std::uintptr_t opening{};
    std::size_t count{};

    void reset(std::uintptr_t next = 0) noexcept {
        opening = next;
        count = 0;
    }

    bool post(std::uintptr_t identity, unsigned key, std::uint64_t now) noexcept {
        if (!identity || identity != opening || !key || count == taps.size()) return false;
        taps[count++] = {key, now};
        return true;
    }

    unsigned take(std::uintptr_t identity, std::uint64_t now, unsigned* expired = nullptr) noexcept {
        if (!identity || identity != opening) return 0;
        while (count) {
            const auto tap = taps[0];
            for (std::size_t i = 1; i < count; ++i) taps[i - 1] = taps[i];
            --count;
            if (now - tap.at <= 250) return tap.key;
            if (expired) ++*expired;
        }
        return 0;
    }
};

constexpr bool journalProbeDesktop(std::wstring_view name) noexcept {
    constexpr std::wstring_view prefix = L"CodexVR_";
    return name == L"Default" || (name.size() > prefix.size() && name.starts_with(prefix));
}
constexpr std::uint32_t journalStockFlags = 0x40f2b;
enum class JournalPage : int { unknown = -1, quests = 0, stats = 1, system = 2 };

constexpr JournalPage journalPage(double value) noexcept {
    if (value == 0) return JournalPage::quests;
    if (value == 1) return JournalPage::stats;
    if (value == 2) return JournalPage::system;
    return JournalPage::unknown;
}

constexpr bool journalCanRunWorld(JournalPage page, bool verifiedMovie, bool systemBusy) noexcept {
    return verifiedMovie && page == JournalPage::quests && !systemBusy;
}

constexpr Decision observeJournalShow(std::uint32_t flags, unsigned message, unsigned result,
                                      bool stockInsertion, bool matchesMenu, bool ownsLocks,
                                      std::uint32_t stackPauses, bool tabHandoff) noexcept {
    if (!tabHandoff || flags != journalStockFlags || stackPauses != 0) return Decision::forwarded;
    auto candidate = flags & ~0x20u;
    const auto decision = applyShow(candidate, message, result, stockInsertion, matchesMenu, ownsLocks);
    return decision == Decision::changed ? Decision::trackPaused : decision;
}
}

