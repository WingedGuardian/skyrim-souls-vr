#pragma once
#include <cstdint>

namespace soulsInventory::native {
// Primitive state policy only. Facts are computed by the native adapter, not a
// caller-supplied native qualification or permission to clear a pause bit.
struct InventoryClosedFacts {
    bool context{}, closedName{}, mapMatches{}, flagOnStack{}, stackContains{}, paused{}, retainedOwner{};
    // Exact retained object, not the possibly foreign current map entry.
    [[nodiscard]] constexpr bool offStackRetained() const noexcept {
        return context && closedName && retainedOwner && !flagOnStack && !stackContains;
    }
    [[nodiscard]] constexpr bool offStackOwned() const noexcept {
        return context && closedName && mapMatches && !flagOnStack && !stackContains;
    }
};
class InventoryClosePolicy {
public:
    [[nodiscard]] bool arm(std::uint64_t generation) noexcept {
        if(active_ || !generation || generation<=last_)return false;
        active_=generation;last_=generation;return true;
    }
    [[nodiscard]] bool recordOwnedClear(std::uint64_t generation) noexcept {
        if(generation!=active_ || !active_ || cleared_)return false;
        cleared_=true;return true;
    }
    [[nodiscard]] bool acceptsClose(std::uint64_t generation,const InventoryClosedFacts& f) const noexcept {
        return active_ && generation==active_ && cleared_ && !closed_ && f.offStackOwned();
    }
    void recordClosed() noexcept {closed_=true;}
    [[nodiscard]] bool acceptsMainRepair(std::uint64_t generation,const InventoryClosedFacts& f) const noexcept {
        return active_ && generation==active_ && cleared_ && f.offStackRetained();
    }
    void recordMainRepair() noexcept {mainRepaired_=true;}
    [[nodiscard]] bool observedClosedEvent() const noexcept {return closed_;}
    [[nodiscard]] bool observedMainOffStack() const noexcept {return mainRepaired_;}
    [[nodiscard]] bool verifyOnMain(std::uint64_t generation,const InventoryClosedFacts& f) noexcept {
        if(generation!=active_ || !active_ || !cleared_ || (!closed_ && !mainRepaired_) || !f.offStackRetained() || !f.paused)return false;
        verified_=true;return true;
    }
    [[nodiscard]] bool mayRelease(std::uint64_t generation,const InventoryClosedFacts& f) const noexcept {
        return active_ && generation==active_ && f.offStackOwned() && f.paused && (!cleared_ || verified_);
    }
    [[nodiscard]] bool mayRetire(std::uint64_t generation,const InventoryClosedFacts& f) const noexcept {
        return active_ && generation==active_ && f.offStackRetained() && f.paused && (!cleared_ || verified_);
    }
    void release() noexcept {active_=0;cleared_=closed_=mainRepaired_=verified_=false;}
    [[nodiscard]] std::uint64_t generation() const noexcept {return active_;}
private:
    std::uint64_t active_{},last_{};
    bool cleared_{},closed_{},mainRepaired_{},verified_{};
};
}
