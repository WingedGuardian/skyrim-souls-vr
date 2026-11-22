#pragma once
#include "owned_inventory_close.hpp"
#include "inventory_runtime_policy.hpp"
#include "native_frame_fence.hpp"
#include "owned_ui_drain.hpp"

namespace soulsInventory::native {
enum class InventoryRuntimeFault:std::uint32_t {
    none=0,binding=1,nativeFence=2,uiDrain=4,uiContext=8,factory=16,
    admission=32,rollback=64,ownership=128,retirement=256,reentry=512
};
// Resident PRODUCT bridge. Default-off; configure(false) performs no native
// registration, factory write, menu mutation or native-object construction.
class InventoryRuntime {
public:
    static InventoryRuntime& resident();
    // Quiescent inputLoaded binding BEFORE hook publication; drain_ is immutable
    // thereafter, including for a foreign-thread factory fallback's fail().
    [[nodiscard]] bool configure(std::uintptr_t imageBase,std::uint32_t validatedMain,OwnedUiDrain<>& drain,bool requested=false) noexcept;
    void observeFence(const NativeFenceTicket& ticket,bool expectedNormal) noexcept;
    void observeUi(const UiDrainState& state) noexcept;
    // Called inside the admitted Main guard. Both methods acquire/release only
    // short CS->UI scopes; original ProcessMessages runs BETWEEN their scopes.
    [[nodiscard]] bool beforeMessages(const NativeFenceTicket& ticket,OwnedUiDrain<>& drain);
    [[nodiscard]] bool afterMessages();
    void abortBody() noexcept;
    // Called after the four-call Main guard has unwound. No wait/replay/queue:
    // refs remain retained unless current fence and actual tail/body drain hold.
    void afterMain(const NativeFenceTicket& ticket,OwnedUiDrain<>& drain);
    [[nodiscard]] bool requested() const noexcept{return requested_.load();}
    [[nodiscard]] bool failed() const noexcept{return faults_.load()!=0;}
    [[nodiscard]] std::uint32_t faults() const noexcept{return faults_.load();}
    [[nodiscard]] std::uint64_t clearCount() const noexcept{return clears_.load();}
    [[nodiscard]] std::uint64_t rollbackCount() const noexcept{return rollbacks_.load();}
    [[nodiscard]] std::uint32_t beforeFlags() const noexcept{return beforeFlags_.load();}
    [[nodiscard]] std::uint32_t afterFlags() const noexcept{return afterFlags_.load();}
    [[nodiscard]] std::uint64_t openCount() const noexcept{return opens_.load();}
    [[nodiscard]] std::uint64_t openGeneration() const noexcept{return openGeneration_.load();}
    [[nodiscard]] std::uint64_t openFence() const noexcept{return openFence_.load();}
    [[nodiscard]] std::uintptr_t openIdentity() const noexcept{return openIdentity_.load();}
    [[nodiscard]] std::uint32_t openFlags() const noexcept{return openFlags_.load();}
    [[nodiscard]] std::uint32_t openWitness() const noexcept{return openWitness_.load();}
    [[nodiscard]] std::uint64_t closeCount() const noexcept{return closes_.load();}
    [[nodiscard]] std::uint64_t closeGeneration() const noexcept{return closedGeneration_.load();}
    RE::IMenu* create(std::uintptr_t actualCallerReturn);
private:
    InventoryRuntime()=default;
    ~InventoryRuntime()=default;
    void fail(InventoryRuntimeFault why) noexcept;
    [[nodiscard]] bool currentAdmission() const noexcept;
    [[nodiscard]] bool installLocked();
    void admitLocked(RE::IMenu& menu,bool unpublished,std::uintptr_t actualCallerReturn);
    [[nodiscard]] bool cancelLocked(RE::IMenu& menu,UiOwnerToken owner);
    [[nodiscard]] bool stageRolledBackLocked(std::uint64_t generation);
    void refreshLocked();
    void captureOpenLocked();
    std::atomic<bool> requested_{};
    std::atomic<std::uint32_t> faults_{};
    std::atomic<std::uint64_t> clears_{},rollbacks_{};
    std::atomic<std::uint32_t> beforeFlags_{},afterFlags_{};
    std::atomic<std::uint64_t> opens_{},openGeneration_{},openFence_{},closes_{},closedGeneration_{};
    std::atomic<std::uintptr_t> openIdentity_{};
    std::atomic<std::uint32_t> openFlags_{},openWitness_{};
    std::uintptr_t base_{};
    std::uint32_t main_{};
    std::atomic<RE::UI::Create_t*> original_{};
    bool publicationAttempted_{},installed_{},active_{};
    unsigned creatorDepth_{};
    std::uint64_t lastSequence_{},nativeGeneration_{};
    RE::BSFixedString inventoryName_;
    NativeFenceTicket activeFence_{};
    OwnedUiDrain<>* drain_{};
    UiOwnerToken owner_{};
};
}
