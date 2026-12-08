#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace controllerMenus {
// Low bit is the current owner. The remaining bits count acquisitions even
// if a menu opens and closes before PlayerControls sees the batch.
constexpr bool hasMenuFocus(std::uint64_t state) noexcept { return state & 1; }
constexpr std::uint64_t focusGeneration(std::uint64_t state) noexcept { return state >> 1; }

constexpr std::uint64_t updateMenuFocus(std::uint64_t state, bool focused) noexcept {
    if (hasMenuFocus(state) == focused) return state;
    return focused ? state + 3 : state - 1;
}

constexpr bool menuOwnsBatch(std::uint64_t entry, std::uint64_t now) noexcept {
    return hasMenuFocus(entry) || hasMenuFocus(now) || focusGeneration(entry) != focusGeneration(now);
}

struct ControllerResume {
    static constexpr unsigned firstDevice = 2, lastDevice = 8;
    static constexpr std::size_t stickCount = (lastDevice - firstDevice + 1) * 2;
    std::array<bool, stickCount> heldAxes{};
    // Only controls actually observed in a menu need a release handoff.
    std::array<std::uint64_t, 128> menuButtons{};
    std::size_t buttonCount{};

    bool pending() const noexcept {
        return buttonCount != 0 || std::any_of(heldAxes.begin(), heldAxes.end(), [](bool held) { return held; });
    }

    bool button(bool focused, unsigned device, std::uint32_t code, bool pressed, bool fresh) noexcept {
        if (!focused && !buttonCount) return true;
        const auto key = (static_cast<std::uint64_t>(device) << 32) | code;
        auto end = menuButtons.begin() + buttonCount;
        auto found = std::find(menuButtons.begin(), end, key);
        if (found != end) {
            if (!pressed || (!focused && fresh)) *found = menuButtons[--buttonCount];
            return !focused && pressed && fresh;
        }
        if (focused && pressed && buttonCount < menuButtons.size()) menuButtons[buttonCount++] = key;
        return !focused;
    }

    bool stick(bool focused, std::size_t axis, bool neutral) noexcept {
        if (focused || neutral) heldAxes[axis] = !neutral;
        return !focused && !heldAxes[axis];
    }

    void disconnected(unsigned device) noexcept {
        const std::size_t axis = (device - firstDevice) * 2;
        heldAxes[axis] = heldAxes[axis + 1] = false;
        const auto end = std::remove_if(menuButtons.begin(), menuButtons.begin() + buttonCount,
            [device](auto code) { return (code >> 32) == device; });
        buttonCount = static_cast<std::size_t>(end - menuButtons.begin());
    }
};
}
