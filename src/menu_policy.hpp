#pragma once
#include <cmath>
#include <cstdint>
#include <string_view>

namespace controllerMenus {
struct MenuSettings {
    bool selector{}, inventory{}, magic{}, favorites{};
    bool container{}, barter{}, gift{}, pickpocket{};
    bool book{}, lockpicking{}, training{}, followerGear{};
    bool journalBrowseExperiment{}, journalInputTrace{}, menuDiagnostics{};
    bool suppressJumpAndCrouch{}, bookDeferredUnpause{};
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

enum class StickAction { forward, rearm, suppress };

inline StickAction gameplayStickAction(bool menuOwnsInput, bool waitsForNeutral, bool jump, float y) noexcept {
    if (!std::isfinite(y)) return StickAction::forward;
    if (std::abs(y) < 0.25f) return StickAction::rearm;
    if (waitsForNeutral || (menuOwnsInput && (jump ? y > 0.85f : y < -0.85f)))
        return StickAction::suppress;
    return StickAction::forward;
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

constexpr bool bookCanRelease(std::uint32_t flags, std::uint32_t pauses, bool pageTexture, bool pageSetup) noexcept {
    return pauses == 1 && (flags & (pauseBit | onStackBit | freezeBits)) == (pauseBit | onStackBit) &&
           pageTexture && pageSetup;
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

constexpr bool journalProbeDesktop(std::wstring_view name) noexcept {
    constexpr std::wstring_view prefix = L"CodexVR_";
    return name == L"Default" || (name.size() > prefix.size() && name.starts_with(prefix));
}
constexpr std::uint32_t journalStockFlags = 0x40f2b;
constexpr std::uint32_t journalClearedFlags = pauseBit | 0x20;
constexpr Decision applyJournalProbe(std::uint32_t& flags, unsigned message, unsigned result,
                                     bool stockInsertion, bool matchesMenu, bool ownsLocks,
                                     std::uint32_t stackPauses) noexcept {
    // Restrict the experiment to the known initial Journal state with no paused parent.
    if (flags != journalStockFlags || stackPauses != 0) return Decision::forwarded;
    auto candidate = flags & ~0x20u;
    const auto decision = applyShow(candidate, message, result, stockInsertion, matchesMenu, ownsLocks);
    if (decision == Decision::changed) flags = candidate;
    return decision;
}
}

