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
    std::array<bool, stickCount> activeAxes{}, heldAxes{};
    // Seven stock controller device IDs. Physical button identities are
    // independent of the remapped gameplay action and may use the full uint32.
    std::array<std::uint64_t, 128> gameplayButtons{};
    std::uint64_t generation{};

    void enter(std::uint64_t next) noexcept {
        if (generation == next) return;
        generation = next;
        heldAxes = activeAxes;
        gameplayButtons.fill(0);
    }

    bool button(bool focused, unsigned device, std::uint32_t code, bool pressed, bool fresh) noexcept {
        if (focused) return false;
        if (!generation) return true;
        const auto key = (static_cast<std::uint64_t>(device) << 32) | code;
        auto found = std::find(gameplayButtons.begin(), gameplayButtons.end(), key);
        if (found != gameplayButtons.end()) {
            if (!pressed) *found = 0;
            return true;
        }
        if (!pressed || !fresh) return false;
        auto free = std::find(gameplayButtons.begin(), gameplayButtons.end(), 0);
        if (free == gameplayButtons.end()) return false;
        *free = key;
        return true;
    }

    bool stick(bool focused, std::size_t axis, bool neutral) noexcept {
        activeAxes[axis] = !neutral;
        if (focused || neutral) heldAxes[axis] = !neutral;
        return !focused && !heldAxes[axis];
    }

    void disconnected(unsigned device) noexcept {
        const std::size_t axis = (device - firstDevice) * 2;
        activeAxes[axis] = activeAxes[axis + 1] = heldAxes[axis] = heldAxes[axis + 1] = false;
        for (auto& button : gameplayButtons)
            if ((button >> 32) == device) button = 0;
    }
};
}
