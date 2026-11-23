#pragma once
#include <RE/U/UI.h>
#include <RE/M/MenuOpenCloseEvent.h>
#include "owned_inventory_close_policy.hpp"
#include "owned_inventory_retirement.hpp"

namespace soulsInventory::native {
// Experimental inventory component, wired only by InventoryRuntime (not part of release builds'
// configuration). Nothing here clears a pause bit, enables gameplay, supplies a drain fence, or
// qualifies the factory/unpause caller.
class OwnedInventoryClose final : public RE::BSTEventSink<RE::MenuOpenCloseEvent> {
public:
    using Source=RE::BSTEventSource<RE::MenuOpenCloseEvent>;
    static OwnedInventoryClose& resident();

    // Main must already own native global CS318B978 then UI+158. The image/Main
    // identity must come from the independently qualified product context.
    // Registration is refused during notification; supported PrependEventSink
    // establishes first position only at this registration, never future order.
    [[nodiscard]] bool registerAtQualifiedMainBoundary(RE::UI& ui,std::uintptr_t imageBase,std::uint32_t mainThread);
    // Already-mapped cached Inventory only. Captures original paused state and
    // strong menu/name ownership BEFORE an independently qualified future clear.
    // Caller MUST keep one unbroken CS->UI ownership scope from arm through its
    // clear to recordOwnedClear; separate API calls do not prove that scope.
    // Arm/record refuse notification-in-progress or loss of first membership.
    [[nodiscard]] bool armBeforeClear(std::uint64_t generation,RE::IMenu& expected,const RE::BSFixedString& name);
    // Only for the original native creator return, before publication.
    // Caller must supply its actual F1ADB0 return site and preserve the raw
    // creator reference; this acquires exactly one EXTRA strong reference.
    // Original paused object is untouched on refusal. Same uninterrupted
    // CS/UI/Main scope must cover arm -> own clear -> recordOwnedClear.
    [[nodiscard]] bool armUnpublishedBeforeClear(std::uint64_t generation,RE::IMenu& expected,
        const RE::BSFixedString& name,std::uintptr_t creatorCallerReturn);
    // Move refs to an empty resident slot under native locks, after actual
    // external worker/Main/callback drain. No reference is dropped here.
    [[nodiscard]] bool retireAfterExternalDrainOnMain(std::uint64_t generation);
    // Actual drops on Main OUTSIDE all native UI/source locks and bookkeeping
    // locks. Pending remains set through destructor reentry and any failure.
    [[nodiscard]] bool releaseRetiredOnMain(std::uint64_t generation);
    // Records the future caller's OWN intervening clear; does not perform it or
    // make its admission/scheduling safe. Refuses a currently paused/mismatched menu.
    [[nodiscard]] bool recordOwnedClear(std::uint64_t generation);
    // Independently repair a missed event from fresh matched off-stack state.
    // No helper/count/event is invoked; this does NOT prove worker/Main drain.
    [[nodiscard]] bool repairOffStackOnMain(std::uint64_t generation);
    // Requires event OR distinct Main off-stack evidence plus fresh state.
    // Event provenance is never manufactured. This is NOT a drain proof.
    [[nodiscard]] bool verifyClosedOnMain(std::uint64_t generation);
    // Caller must separately prove actual UI/Main drain and callback completion.
    // Native refs are released only here on qualified Main, never by the sink.
    [[nodiscard]] bool releaseAfterExternalDrainOnMain(std::uint64_t generation);

    RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* event,Source* source) override;
private:
    // Narrow runtime friend: inspect held ownership; rollback staging moves
    // EXTRA refs to empty retired storage without dropping them. No other
    // private mutation or bypass of this component is authorized.
    friend class InventoryRuntime;
    OwnedInventoryClose()=default;
    ~OwnedInventoryClose() override=default;
    [[nodiscard]] bool context(bool requireMain) const noexcept;
    [[nodiscard]] InventoryClosedFacts facts(bool closedName) const noexcept;
    [[nodiscard]] Source* source() const noexcept;
    std::uintptr_t imageBase_{};
    std::uint32_t mainThread_{};
    RE::UI* ui_{};
    bool registered_{},publicationAttempted_{};
    // Every access after registration is under the verified native CS/UI locks.
    // Resident sink intentionally has process lifetime; cleanup is explicit.
    RE::GPtr<RE::IMenu> menu_;
    RE::BSFixedString name_;
    InventoryClosePolicy policy_;
    InventoryRetirement retirement_;
    RE::GPtr<RE::IMenu> retiredMenu_;
    RE::BSFixedString retiredName_;
    std::uint64_t retiredGeneration_{};
    bool unpublished_{};
};
}
