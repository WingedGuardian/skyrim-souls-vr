#pragma once
#include <atomic>
#include <cstdint>

namespace soulsInventory::native {
// Product state only: does not prove native identity, lock absence or drain.
// Pending blocks new arming through both native reference drops and reentry.
enum class InventoryRetirementPhase : std::uint32_t { empty, pending, releasing, failed };
class InventoryRetirement {
    std::atomic<InventoryRetirementPhase> phase_{InventoryRetirementPhase::empty};
public:
    [[nodiscard]] bool reserve() noexcept {
        auto expected=InventoryRetirementPhase::empty;
        return phase_.compare_exchange_strong(expected,InventoryRetirementPhase::pending);
    }
    [[nodiscard]] bool beginRelease() noexcept {
        auto expected=InventoryRetirementPhase::pending;
        return phase_.compare_exchange_strong(expected,InventoryRetirementPhase::releasing);
    }
    // Call ONLY after both native reference drops return. No early admission.
    [[nodiscard]] bool completeRelease() noexcept {
        auto expected=InventoryRetirementPhase::releasing;
        return phase_.compare_exchange_strong(expected,InventoryRetirementPhase::empty);
    }
    void failRelease() noexcept {
        auto expected=InventoryRetirementPhase::releasing;
        phase_.compare_exchange_strong(expected,InventoryRetirementPhase::failed);
    }
    // This is also the sequence used by the native adapter. No lock is held
    // across either destructor/callback, and failed drops are never retried.
    template<class MenuDrop,class NameDrop>
    [[nodiscard]] bool attemptRelease(MenuDrop&& menuDrop,NameDrop&& nameDrop) {
        if(!beginRelease())return false;
        try {menuDrop();nameDrop();}
        catch(...){failRelease();return false;}
        return completeRelease();
    }
    [[nodiscard]] InventoryRetirementPhase phase() const noexcept {return phase_.load();}
    [[nodiscard]] bool blocksArming() const noexcept {return phase()!=InventoryRetirementPhase::empty;}
};
}
