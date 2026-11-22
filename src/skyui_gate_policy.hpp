#pragma once
// Pure decisions for the SkyUI VR controller gate; no Windows, engine or OpenVR types, so the
// logic is unit tested on its own (tests/skyui_gate_tests.cpp).
//
// Main-thread polls always reach SkyUI, exactly as stock. A poll copied from another thread is
// delivered later on the main thread only if no main-thread poll was delivered for that device
// after the copy was taken (the main thread's state is then at least as new). Ordering uses a
// per-device delivery epoch, not OpenVR packet numbers, so it does not depend on how a runtime
// (SteamVR, OpenComposite) advances or resets unPacketNum.
#include <cstdint>

namespace skyuiGate {

// The main thread bumps a device's epoch on entry, before it delivers. A copy records the epoch
// it saw; it is still the newest state only if the epoch has not moved since.
constexpr bool deliverDeferred(std::uint32_t epochAtCopy, std::uint32_t epochNow) noexcept {
    return epochAtCopy == epochNow;
}

// Device indices the gate tracks (OpenVR k_unMaxTrackedDeviceCount).
constexpr std::uint32_t maxDevices = 64;
constexpr bool trackedDevice(std::uint32_t index) noexcept { return index < maxDevices; }

// A copied state must at least hold the packet number and fit the slot.
constexpr bool copyableSize(std::uint32_t size, std::uint32_t slotSize) noexcept {
    return size >= sizeof(std::uint32_t) && size <= slotSize;
}

}  // namespace skyuiGate
