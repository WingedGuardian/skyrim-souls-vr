#pragma once
// Pure decisions for the SkyUI VR controller gate; no Windows, engine or OpenVR types, so the
// logic is unit tested on its own (tests/skyui_gate_tests.cpp).
//
// Every controller poll, from any thread, is copied into a per-device slot and delivered to
// SkyUI from the SKSE UI task: newest state per device, one delivery per device per task.
#include <cstdint>

namespace skyuiGate {

// Device indices the gate tracks (OpenVR k_unMaxTrackedDeviceCount).
constexpr std::uint32_t maxDevices = 64;
constexpr bool trackedDevice(std::uint32_t index) noexcept { return index < maxDevices; }

// A copied state must at least hold the packet number and fit the slot.
constexpr bool copyableSize(std::uint32_t size, std::uint32_t slotSize) noexcept {
    return size >= sizeof(std::uint32_t) && size <= slotSize;
}

// The engine's UI ownership as the Souls menu code reads it (UI+0x158 {owner thread, depth} and
// the outer critical section): delivery is serialized with menu processing only when the
// delivering thread owns both.
constexpr bool ownsUi(std::uint32_t thread, std::uint32_t csOwner, std::int32_t csDepth,
                      std::uint32_t uiOwner, std::uint32_t uiDepth) noexcept {
    return thread != 0 && csOwner == thread && csDepth > 0 && uiOwner == thread && uiDepth != 0;
}

}  // namespace skyuiGate
