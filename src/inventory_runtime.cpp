#include <SKSE/Impl/PCH.h>
#include "inventory_runtime.hpp"
#include "inventory_creation.hpp"
#include "inventory_native_contract.hpp"
#include <intrin.h>

namespace soulsInventory::native {
namespace {
constexpr std::uintptr_t uiRva=0x1F83200,servingRva=0x2FEB130,csRva=0x318B978,creatorRva=0x8BE220;
constexpr std::uint32_t pauseBit=1,onStackBit=0x40;
struct ErrorScope {DWORD value{GetLastError()};~ErrorScope(){SetLastError(value);}};
template<class T>T read(std::uintptr_t address) noexcept{return *reinterpret_cast<volatile const T*>(address);}
class UiScope {
    CRITICAL_SECTION* cs_{};
public:
    RE::UI* ui{};
    UiScope(std::uintptr_t base,std::uint32_t main){
        if(!base || GetCurrentThreadId()!=main || base!=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)))return;
        cs_=reinterpret_cast<CRITICAL_SECTION*>(base+csRva);EnterCriticalSection(cs_);
        ui=read<RE::UI*>(base+uiRva);
        if(ui)ui->processMessagesLock.Lock();
    }
    ~UiScope(){if(ui)ui->processMessagesLock.Unlock();if(cs_)LeaveCriticalSection(cs_);}
    UiScope(const UiScope&)=delete;
};
bool ticketCurrent(std::uintptr_t base,std::uint32_t main,const NativeFenceTicket& ticket) noexcept {
    if(!base || !ticket.present || !ticket.valid || !ticket.sequence || ticket.mainThread!=main || GetCurrentThreadId()!=main)return false;
    const auto serving=read<std::uintptr_t>(base+servingRva);
    return serving && serving==ticket.serving && read<std::uintptr_t>(serving+0x68)==ticket.finish && read<std::uint32_t>(serving+0x74)==0;
}
bool stackContains(const RE::UI& ui,const RE::IMenu* menu) noexcept {
    for(const auto& item:ui.menuStack)if(item.get()==menu)return true;
    return false;
}
__declspec(noinline) RE::IMenu* factoryBridge(){
    const auto incoming=GetLastError();
    const auto caller=reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    auto& runtime=InventoryRuntime::resident();SetLastError(incoming);
    return runtime.create(caller);
}
}
InventoryRuntime& InventoryRuntime::resident(){static auto* value=new InventoryRuntime;return *value;}
bool InventoryRuntime::configure(std::uintptr_t base,std::uint32_t main,OwnedUiDrain<>& drain,bool requested) noexcept {
    if(base_ || !base || !main)return false;
    base_=base;main_=main;drain_=&drain;requested_=requested;return true;
}
void InventoryRuntime::fail(InventoryRuntimeFault why) noexcept {
    faults_.fetch_or(static_cast<std::uint32_t>(why));
    if(drain_)drain_->fail();
}
void InventoryRuntime::observeFence(const NativeFenceTicket& ticket,bool expectedNormal) noexcept {
    if(!requested())return;
    if((ticket.present && !ticket.valid) || (expectedNormal && !ticket.present))fail(InventoryRuntimeFault::nativeFence);
}
void InventoryRuntime::observeUi(const UiDrainState& state) noexcept {
    if(requested() && (!state.healthy || state.untracked))fail(InventoryRuntimeFault::uiDrain);
}
bool InventoryRuntime::currentAdmission() const noexcept {
    if(!requested() || failed() || !active_ || !drain_ || !ticketCurrent(base_,main_,activeFence_))return false;
    const auto state=drain_->state();
    return state.healthy && !state.untracked && state.mainActive && state.mainThread==main_ && !state.nativeBodies;
}
bool InventoryRuntime::installLocked(){
    auto& native=OwnedInventoryClose::resident();
    auto* ui=read<RE::UI*>(base_+uiRva);
    if(!ui)return false;
    if(!native.registered_ && !native.registerAtQualifiedMainBoundary(*ui,base_,main_))return false;
    if(!native.context(true))return false;
    if(inventoryName_.empty())inventoryName_=RE::BSFixedString("InventoryMenu");
    if(std::memcmp(reinterpret_cast<const void*>(base_+creatorRva),inventory_contract::creator.data(),inventory_contract::creator.size())!=0)return false;
    // Registration/name work finishes BEFORE lookup. No native call or rehash
    // occurs between this fresh lookup and the conditional pointer publication.
    for(auto& entry:ui->menuMap){
        if(entry.first!=inventoryName_)continue;
        if(installed_)return entry.second.create==&factoryBridge;
        const auto result=publishInventoryFactory(requested(),reinterpret_cast<RE::UI::Create_t*>(base_+creatorRva),
            static_cast<RE::UI::Create_t*>(&factoryBridge),entry.second.create,original_,publicationAttempted_);
        installed_=result==FactoryPublication::installed;return installed_;
    }
    return false;
}
bool InventoryRuntime::beforeMessages(const NativeFenceTicket& ticket,OwnedUiDrain<>& drain){
    const ErrorScope error;
    if(!requested())return true;
    if(GetCurrentThreadId()!=main_ || active_){fail(InventoryRuntimeFault::reentry);return false;}
    if(drain_!=&drain){fail(InventoryRuntimeFault::binding);return false;}
    if(failed() || !ticketCurrent(base_,main_,ticket) || ticket.sequence<=lastSequence_){fail(InventoryRuntimeFault::nativeFence);return false;}
    const auto state=drain.state();
    if(!state.healthy || state.untracked || !state.mainActive || state.mainThread!=main_ || state.nativeBodies){fail(InventoryRuntimeFault::uiDrain);return false;}
    lastSequence_=ticket.sequence;activeFence_=ticket;active_=true;
    try{
        UiScope scope(base_,main_);if(!scope.ui || !installLocked()){fail(InventoryRuntimeFault::factory);return false;}
        refreshLocked();
        auto& native=OwnedInventoryClose::resident();
        if(failed() || native.policy_.generation() || native.retirement_.blocksArming())return !failed();
        for(const auto& entry:scope.ui->menuMap){
            if(entry.first==inventoryName_){if(entry.second.menu)admitLocked(*entry.second.menu,false,0);break;}
        }
    }catch(...){fail(InventoryRuntimeFault::admission);}
    // Both native locks are released before original ProcessMessages is called.
    return !failed();
}
void InventoryRuntime::admitLocked(RE::IMenu& menu,bool unpublished,std::uintptr_t caller){
    auto& native=OwnedInventoryClose::resident();
    if(!currentAdmission() || !native.context(true) || native.policy_.generation() || native.retirement_.blocksArming())return;
    if(unpublished && caller!=base_+0xF1ADB0)return;
    RE::BSSpinLockGuard sourceLock(native.source()->lock);
    if(native.source()->notifying || native.source()->sinks.empty() || native.source()->sinks.front()!=&native)return;
    auto prepared=menu.menuFlags.underlying();
    if(prepareInventoryFlags(prepared,{true,true,true})!=InventoryPreparation::unpaused)return;
    if(stackContains(*native.ui_,&menu))return;
    UiOwnerToken token{};
    const auto result=attemptInventoryClear(true,true,
        [&]{token=drain_->claim(reinterpret_cast<std::uintptr_t>(&menu),main_);if(token)owner_=token;return static_cast<bool>(token);},
        [&]{const auto armed=unpublished?native.armUnpublishedBeforeClear(token.generation,menu,inventoryName_,caller):native.armBeforeClear(token.generation,menu,inventoryName_);
             if(armed)nativeGeneration_=token.generation;return armed;},
        [&](bool& changed){beforeFlags_=menu.menuFlags.underlying();changed=true;menu.menuFlags=static_cast<RE::IMenu::Flag>(prepared);afterFlags_=menu.menuFlags.underlying();++clears_;},
        [&]{return native.recordOwnedClear(token.generation);},
        [&]() noexcept {menu.menuFlags=static_cast<RE::IMenu::Flag>(menu.menuFlags.underlying()|pauseBit);++rollbacks_;return (menu.menuFlags.underlying()&pauseBit)!=0;},
        [&]{return cancelLocked(menu,token);});
    if(!result.committed && result.claimed)fail(result.changed && !result.rolledBack?InventoryRuntimeFault::rollback:InventoryRuntimeFault::admission);
}
bool InventoryRuntime::stageRolledBackLocked(std::uint64_t generation){
    auto& native=OwnedInventoryClose::resident();
    if(!native.context(true) || native.retirement_.blocksArming() || native.policy_.generation()!=generation || !native.menu_)return false;
    // Caller owns CS/UI/source in an uninterrupted pre-publication rollback.
    // This is NOT retireAfterExternalDrain: no ref is dropped and no body/tail
    // drain is pretended. Drops still wait for afterMain's actual drain checks.
    const auto facts=native.facts(true);
    if(!facts.offStackRetained() || !facts.paused || native.retiredMenu_ || !native.retiredName_.empty())return false;
    if(!native.policy_.mayRetire(generation,facts)){
        if(!native.repairOffStackOnMain(generation) || !native.policy_.mayRetire(generation,native.facts(true)))return false;
    }
    if(!native.retirement_.reserve())return false;
    native.retiredGeneration_=generation;
    native.retiredMenu_=std::move(native.menu_);native.retiredName_=std::move(native.name_);
    native.policy_.release();native.unpublished_=false;
    return true;
}
bool InventoryRuntime::cancelLocked(RE::IMenu& menu,UiOwnerToken token){
    auto& native=OwnedInventoryClose::resident();
    if(!native.context(true) || !(menu.menuFlags.underlying()&pauseBit) || (menu.menuFlags.underlying()&onStackBit) || stackContains(*native.ui_,&menu))return false;
    if(!drain_->confirmSafe(token,SafeMenuState::pausedOffStack,native.ui_->numPausesGame,main_))return false;
    owner_={};
    if(native.policy_.generation()==token.generation){
        if(!stageRolledBackLocked(token.generation))return false;
        nativeGeneration_=0;
    }
    return true;
}
RE::IMenu* InventoryRuntime::create(std::uintptr_t caller){
    const auto incoming=GetLastError();
    const auto original=original_.load(std::memory_order_acquire);
    if(!original){fail(InventoryRuntimeFault::binding);SetLastError(incoming);return nullptr;}
    const bool main=GetCurrentThreadId()==main_;
    const bool outer=main && creatorDepth_==0;
    struct Depth {unsigned* value;explicit Depth(unsigned* p):value(p){if(value)++*value;}~Depth(){if(value)--*value;}} depth(main?&creatorDepth_:nullptr);
    return forwardInventoryCreator(original,incoming,[]{return GetLastError();},
        [](DWORD value){SetLastError(value);},
        [&](RE::IMenu* menu){if(outer && currentAdmission())admitLocked(*menu,true,caller);},
        [&]() noexcept {fail(InventoryRuntimeFault::admission);});
}
void InventoryRuntime::captureOpenLocked(){
    // Scalar snapshot AFTER actual ProcessMessages, still inside the same Main
    // guard/current native fence. Cache preparation alone cannot satisfy this.
    auto& native=OwnedInventoryClose::resident();
    if(!currentAdmission() || !owner_ || nativeGeneration_!=owner_.generation ||
       native.policy_.generation()!=nativeGeneration_ || !native.context(true) ||
       native.menu_.get()!=reinterpret_cast<RE::IMenu*>(owner_.identity))return;
    const auto facts=native.facts(true);
    const auto state=drain_->state();
    // bits0..7: map, flagOnStack, stackContains, pauseCleared, Main guard,
    // healthy UI drain, current native fence, exact retained strong owner.
    const std::uint32_t witness=(facts.mapMatches?1u:0u)|(facts.flagOnStack?2u:0u)|
        (facts.stackContains?4u:0u)|(!facts.paused?8u:0u)|
        (state.mainActive && state.mainThread==main_?16u:0u)|
        (state.healthy && !state.untracked && !state.nativeBodies?32u:0u)|
        (ticketCurrent(base_,main_,activeFence_)?64u:0u)|
        (facts.retainedOwner && state.owner==owner_?128u:0u);
    if(witness!=255)return;
    if(openGeneration_.load()==owner_.generation)return; // One row per owned opening.
    openGeneration_=owner_.generation;openIdentity_=owner_.identity;
    openFence_=activeFence_.sequence;openFlags_=native.menu_->menuFlags.underlying();openWitness_=witness;++opens_;
}
void InventoryRuntime::refreshLocked(){
    auto& native=OwnedInventoryClose::resident();
    if(!nativeGeneration_)return;
    if(!native.context(true) || native.policy_.generation()!=nativeGeneration_ || !native.menu_){fail(InventoryRuntimeFault::ownership);return;}
    const auto facts=native.facts(true);
    if(facts.flagOnStack!=facts.stackContains){fail(InventoryRuntimeFault::ownership);return;}
    if(facts.flagOnStack){
        if(!facts.mapMatches){fail(InventoryRuntimeFault::ownership);return;}
        if(facts.paused){
            // Hide->Show in one native PM can reopen the same cached object
            // after our closed sink restored its bit. Native Show balanced the
            // now-paused insertion. Acknowledge that safe paused fallback;
            // never clear on-stack or fake a new unpaused opening/closure.
            const bool identity=facts.retainedOwner && (!owner_ ||
                (owner_.generation==nativeGeneration_ && owner_.identity==reinterpret_cast<std::uintptr_t>(native.menu_.get())));
            if(!acknowledgesPausedReopen(identity,facts.mapMatches,facts.flagOnStack,facts.stackContains,facts.paused,
                native.ui_->numPausesGame,native.policy_.observedClosedEvent(),native.policy_.observedMainOffStack())){
                fail(InventoryRuntimeFault::ownership);return;
            }
            if(owner_){
                if(!drain_->confirmSafe(owner_,SafeMenuState::pausedOnStack,native.ui_->numPausesGame,main_)){
                    fail(InventoryRuntimeFault::ownership);return;
                }
                owner_={};
            }
        }else if(!owner_)fail(InventoryRuntimeFault::ownership);
        return; // Never change an on-stack pause bit or its native count.
    }
    if(!native.repairOffStackOnMain(nativeGeneration_) || !native.verifyClosedOnMain(nativeGeneration_)){fail(InventoryRuntimeFault::ownership);return;}
    if(owner_){
        if(!drain_->confirmSafe(owner_,SafeMenuState::pausedOffStack,native.ui_->numPausesGame,main_)){fail(InventoryRuntimeFault::ownership);return;}
        owner_={};
    }
    // The owner can already have been acknowledged as a paused-on-stack
    // reopen. Observe its later REAL off-stack closure exactly once anyway.
    if(openGeneration_.load()==nativeGeneration_ && closedGeneration_.load()!=nativeGeneration_){
        closedGeneration_=nativeGeneration_;++closes_;
    }
}
bool InventoryRuntime::afterMessages(){
    const ErrorScope error;
    if(!requested())return true;
    if(active_ && ticketCurrent(base_,main_,activeFence_)){
        try{UiScope scope(base_,main_);if(scope.ui){refreshLocked();captureOpenLocked();}else fail(InventoryRuntimeFault::uiContext);}
        catch(...){fail(InventoryRuntimeFault::ownership);}
    }else fail(InventoryRuntimeFault::nativeFence);
    active_=false;
    return !failed();
}
void InventoryRuntime::abortBody() noexcept {active_=false;if(requested())fail(InventoryRuntimeFault::admission);}
void InventoryRuntime::afterMain(const NativeFenceTicket& ticket,OwnedUiDrain<>& drain){
    const ErrorScope error;
    if(!requested() || GetCurrentThreadId()!=main_ || ticket.sequence<lastSequence_)return;
    if(!inventoryCleanupFenceAllowed(ticketCurrent(base_,main_,ticket),faults(),static_cast<std::uint32_t>(InventoryRuntimeFault::nativeFence)))return;
    if(drain_!=&drain){fail(InventoryRuntimeFault::binding);return;}
    active_=false;
    const auto state=drain.state();
    if(state.mainActive || state.pending || state.nativeBodies || state.untracked)return;
    auto& native=OwnedInventoryClose::resident();
    try{
        UiMainToken recovery{};
        if(!state.healthy && owner_){recovery=drain.beginRecovery(main_);if(!recovery)return;}
        if(recovery){
            struct EndRecovery {OwnedUiDrain<>& drain;UiMainToken token;std::uint32_t main;~EndRecovery(){drain.endMain(token,main);}} end{drain,recovery,main_};
            {UiScope scope(base_,main_);if(scope.ui)refreshLocked();else fail(InventoryRuntimeFault::uiContext);}
        }
        const auto drained=drain.state();if(drained.mainActive || drained.pending || drained.nativeBodies || drained.untracked)return;
        {UiScope scope(base_,main_);if(!scope.ui)return;
         refreshLocked();
         if(owner_)return;
         if(nativeGeneration_){
             const auto facts=native.facts(true);
             if(!facts.offStackRetained() || !facts.paused)return; // Known paused reopen retains record until real close.
             if(!native.retireAfterExternalDrainOnMain(nativeGeneration_)){fail(InventoryRuntimeFault::retirement);return;}
             nativeGeneration_=0;
         }} // All CS/UI/source scopes end BEFORE actual native reference drops.
        if(native.retirement_.phase()==InventoryRetirementPhase::pending){
            if(!native.releaseRetiredOnMain(native.retiredGeneration_))fail(InventoryRuntimeFault::retirement);
        }
    }catch(...){fail(InventoryRuntimeFault::retirement);}
}
}
