#pragma once
#include <cstdint>
namespace soulsInventory::native {
// Called from the established loader only. Off by default; gameplay cannot be
// enabled by this interface. Installation is on the synchronous InputLoaded path.
void configure(bool observe) noexcept;
void inputLoaded() noexcept;
void lifecycle(std::uint32_t type) noexcept;
}
