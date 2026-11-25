#pragma once
#include <cstdint>

namespace controllerMenus {
struct MenuSettings {
    bool selector{}, inventory{}, magic{}, favorites{};
    bool container{}, barter{}, gift{}, pickpocket{};

    constexpr bool any() const noexcept {
        return selector || inventory || magic || favorites || container || barter || gift || pickpocket;
    }
};

constexpr bool containerUnpauses(std::uint32_t mode, const MenuSettings& settings) noexcept {
    switch (mode) {
    case 0: // loot
    case 1: // steal from a container
        return settings.container;
    case 2: // pickpocket
        return settings.pickpocket;
    default: // NPC mode or an unrecognized mode
        return false;
    }
}

enum class CloseAction { forget, keepWatching, restoreCached };
constexpr CloseAction closeAction(bool cacheOwnsOpenedMenu, bool offStack, bool stackFlag) noexcept {
    if (!cacheOwnsOpenedMenu) return CloseAction::forget;
    if (!offStack || stackFlag) return CloseAction::keepWatching;
    return CloseAction::restoreCached;
}

enum class Decision { changed, alreadyUnpaused, forwarded, ignoredShow, onStack, freezeFrame };
constexpr std::uint32_t pauseBit = 1, onStackBit = 0x40, freezeBits = 0x20 | 0x1000000;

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
}

