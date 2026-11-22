#pragma once
#include <RE/I/IMenu.h>
#include <Windows.h>
#include <stdexcept>
namespace soulsInventory {
struct InventoryAdmission {bool requested{}, nativeRelocationQualified{}, normalPhaseHealthy{};};
enum class InventoryPreparation { off, unpaused, nullMenu, activeMenu, unsupportedFlags, alreadyUnpaused };
inline InventoryPreparation prepareInventoryFlags(std::uint32_t& flags,InventoryAdmission admit={}) noexcept {
    using Flag=RE::IMenu::Flag;
    constexpr auto bit=[](Flag f){return static_cast<std::uint32_t>(f);};
    if(!admit.requested || !admit.nativeRelocationQualified || !admit.normalPhaseHealthy)return InventoryPreparation::off;
    if(flags&bit(Flag::kOnStack))return InventoryPreparation::activeMenu;
    if(!(flags&bit(Flag::kPausesGame)))return InventoryPreparation::alreadyUnpaused;
    if(!(flags&bit(Flag::kRequiresUpdate)) || (flags&(bit(Flag::kFreezeFrameBackground)|bit(Flag::kFreezeFramePause)|bit(Flag::kAllowSaving))))
        return InventoryPreparation::unsupportedFlags;
    flags&=~bit(Flag::kPausesGame);
    return InventoryPreparation::unpaused;
}
// Only for the original Inventory creator's return, before native publication.
// No live-menu pause-counter writes. Native insertion/removal own accounting.
inline InventoryPreparation prepareInventory(RE::IMenu* menu,InventoryAdmission admit={}) noexcept {
    if(!admit.requested || !admit.nativeRelocationQualified || !admit.normalPhaseHealthy)return InventoryPreparation::off;
    if(!menu)return InventoryPreparation::nullMenu;
    auto flags=menu->menuFlags.underlying();
    const auto result=prepareInventoryFlags(flags,admit);
    if(result==InventoryPreparation::unpaused)menu->menuFlags=static_cast<RE::IMenu::Flag>(flags);
    return result;
}
struct InventoryCreated {RE::IMenu* menu{};InventoryPreparation preparation{};};
inline InventoryCreated createInventory(RE::IMenu*(*original)(),InventoryAdmission admit={}) {
    if(!original)throw std::invalid_argument("Original Inventory creator required");
    auto* menu=original();const auto error=GetLastError();
    const auto result=prepareInventory(menu,admit);SetLastError(error);return {menu,result};
}
}
