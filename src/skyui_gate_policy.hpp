#pragma once
// Pure decisions for the SkyUI VR controller gate; no Windows, engine or OpenVR types, so the
// logic is unit tested on its own (tests/skyui_gate_tests.cpp).
#include <cstdint>

namespace skyuiGate {

// OpenVR packet numbers only grow; compare with wrap tolerance.
constexpr bool notOlder(std::uint32_t last, std::uint32_t packet) noexcept {
    return static_cast<std::int32_t>(packet - last) >= 0;
}

// Per-controller delivery record. Read and written on the main thread only.
struct Delivered {
    bool any{};
    std::uint32_t packet{};
};

// A main-thread poll is passed through unless it is older than what SkyUI already saw.
// Repeats of the current packet are passed (stock SkyUI receives every poll).
constexpr bool deliverDirect(const Delivered& d, std::uint32_t packet) noexcept {
    return !d.any || notOlder(d.packet, packet);
}

// A packet copied from another thread is delivered later on the main thread only if it is
// strictly newer than anything SkyUI already received; otherwise the main thread already
// delivered this state (or a newer one) and replaying it would reorder input.
constexpr bool deliverDeferred(const Delivered& d, std::uint32_t packet) noexcept {
    return !d.any || (packet != d.packet && notOlder(d.packet, packet));
}

constexpr void markDelivered(Delivered& d, std::uint32_t packet) noexcept {
    d.any = true;
    d.packet = packet;
}

// Device indices the gate tracks (OpenVR k_unMaxTrackedDeviceCount).
constexpr std::uint32_t maxDevices = 64;
constexpr bool trackedDevice(std::uint32_t index) noexcept { return index < maxDevices; }

}  // namespace skyuiGate
