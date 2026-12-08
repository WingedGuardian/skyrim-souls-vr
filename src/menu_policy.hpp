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
    bool menuControllerPriority{}, bookDeferredUnpause{};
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

enum class Decision { changed, alreadyUnpaused, forwarded, ignoredShow, onStack, freezeFrame };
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

constexpr bool lockCanRequestUpdate(std::uint32_t flags, std::uint32_t pauses, bool initialized) noexcept {
    return initializedMenuCanRelease(flags, pauses, !initialized);
}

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
constexpr std::uint32_t journalClearedFlags = pauseBit | 0x20;
constexpr Decision applyJournalProbe(std::uint32_t& flags, unsigned message, unsigned result,
                                     bool stockInsertion, bool matchesMenu, bool ownsLocks,
                                     std::uint32_t stackPauses, bool tabHandoff) noexcept {
    // Restrict the change to the known initial Journal state with no paused parent.
    // Without the tab handoff an unpaused Journal cannot change tabs: keep the stock pause.
    if (!tabHandoff || flags != journalStockFlags || stackPauses != 0) return Decision::forwarded;
    auto candidate = flags & ~0x20u;
    const auto decision = applyShow(candidate, message, result, stockInsertion, matchesMenu, ownsLocks);
    if (decision == Decision::changed) flags = candidate;
    return decision;
}
}

