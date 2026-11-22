#include <SKSE/Impl/PCH.h>
#include "owned_inventory_close.hpp"
#include <Windows.h>
#include <cstddef>

namespace soulsInventory::native {
namespace {
constexpr std::uintptr_t uiSingletonRva=0x1F83200,globalCsRva=0x318B978;
constexpr std::uint32_t stockTimestamp=1525340832u,stockImageSize=60133376u;
constexpr std::uint32_t pauseBit=1,onStackBit=0x40;
static_assert(offsetof(CRITICAL_SECTION,OwningThread)==0x10);
static_assert(offsetof(CRITICAL_SECTION,RecursionCount)==0x0C);
static_assert(sizeof(RE::MenuOpenCloseEvent)==0x10);
static_assert(sizeof(RE::BSSpinLock)==8);
struct LastError {
    DWORD value{GetLastError()};
    ~LastError(){SetLastError(value);}
};
bool readable(const void* pointer,std::size_t size) noexcept {
    auto p=reinterpret_cast<std::uintptr_t>(pointer);if(!p || size>UINTPTR_MAX-p)return false;
    const auto end=p+size;
    while(p<end){
        MEMORY_BASIC_INFORMATION region{};
        if(!VirtualQuery(reinterpret_cast<const void*>(p),&region,sizeof(region)) || region.State!=MEM_COMMIT ||
           (region.Protect&(PAGE_GUARD|PAGE_NOACCESS)) || !(region.Protect&(PAGE_READONLY|PAGE_READWRITE|PAGE_WRITECOPY|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))return false;
        const auto next=reinterpret_cast<std::uintptr_t>(region.BaseAddress)+region.RegionSize;
        if(next<=p)return false;p=next;
    }
    return true;
}
bool supportedImage(std::uintptr_t base) noexcept {
    if(base!=reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr)) || !readable(reinterpret_cast<void*>(base),0x1000))return false;
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE || dos->e_lfanew<0 || dos->e_lfanew>0x800)return false;
    const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    return pe->Signature==IMAGE_NT_SIGNATURE && pe->FileHeader.Machine==IMAGE_FILE_MACHINE_AMD64 &&
        pe->FileHeader.TimeDateStamp==stockTimestamp && pe->OptionalHeader.SizeOfImage==stockImageSize;
}
}
OwnedInventoryClose& OwnedInventoryClose::resident() {
    // SKSE sink is never hot-unloaded. Avoid engine ref destructors during CRT
    // shutdown; successful explicit Main cleanup releases the retained refs.
    static auto* value=new OwnedInventoryClose;
    return *value;
}
OwnedInventoryClose::Source* OwnedInventoryClose::source() const noexcept {
    return ui_?static_cast<Source*>(ui_):nullptr;
}
bool OwnedInventoryClose::context(bool requireMain) const noexcept {
    if(!imageBase_ || !ui_ || !mainThread_)return false;
    const auto thread=GetCurrentThreadId();if(requireMain && thread!=mainThread_)return false;
    const auto singleton=imageBase_+uiSingletonRva;
    const auto* cs=reinterpret_cast<volatile const CRITICAL_SECTION*>(imageBase_+globalCsRva);
    if(!readable(reinterpret_cast<void*>(singleton),sizeof(RE::UI*)) || !readable(const_cast<const CRITICAL_SECTION*>(cs),sizeof(CRITICAL_SECTION)) ||
       !readable(ui_,0x160) || *reinterpret_cast<RE::UI* volatile const*>(singleton)!=ui_)return false;
    if(reinterpret_cast<std::uintptr_t>(cs->OwningThread)!=thread || cs->RecursionCount<=0)return false;
    const auto* owner=reinterpret_cast<volatile const std::uint32_t*>(reinterpret_cast<std::uintptr_t>(ui_)+0x158);
    return owner[0]==thread && owner[1]!=0;
}
bool OwnedInventoryClose::registerAtQualifiedMainBoundary(RE::UI& ui,std::uintptr_t imageBase,std::uint32_t mainThread) {
    const LastError error;
    if(publicationAttempted_ || registered_ || policy_.generation() || !mainThread || GetCurrentThreadId()!=mainThread || !supportedImage(imageBase))return false;
    imageBase_=imageBase;mainThread_=mainThread;ui_=&ui;
    if(!context(true)){imageBase_=0;mainThread_=0;ui_=nullptr;return false;}
    auto* events=source();
    RE::BSSpinLockGuard lock(events->lock);
    if(events->notifying)return false;
    publicationAttempted_=true; // Pin context even if publication/readback throws or fails.
    events->PrependEventSink(this);
    registered_=!events->sinks.empty() && events->sinks.front()==this;
    return registered_;
}
InventoryClosedFacts OwnedInventoryClose::facts(bool closedName) const noexcept {
    InventoryClosedFacts result{};result.context=registered_ && context(false);result.closedName=closedName;
    if(!result.context || !menu_)return result;
    result.retainedOwner=true;
    // Linear lookup avoids temporary interned strings or CRC/native calls in
    // the callback. Do not copy a GPtr or keep a map-entry address over reentry.
    for(const auto& entry:ui_->menuMap){
        if(entry.first==name_){result.mapMatches=entry.second.menu.get()==menu_.get();break;}
    }
    const auto flags=menu_->menuFlags.underlying();
    result.flagOnStack=(flags&onStackBit)!=0;result.paused=(flags&pauseBit)!=0;
    for(const auto& entry:ui_->menuStack)if(entry.get()==menu_.get()){result.stackContains=true;break;}
    return result;
}
bool OwnedInventoryClose::armBeforeClear(std::uint64_t generation,RE::IMenu& expected,const RE::BSFixedString& name) {
    const LastError error;
    if(!registered_ || !context(true) || retirement_.blocksArming() || policy_.generation() || name!=std::string_view("InventoryMenu"))return false;
    auto* events=source();
    RE::BSSpinLockGuard sourceLock(events->lock);
    if(events->notifying || events->sinks.empty() || events->sinks.front()!=this)return false;
    bool matches{};for(const auto& entry:ui_->menuMap)if(entry.first==name){matches=entry.second.menu.get()==&expected;break;}
    if(!matches || !(expected.menuFlags.underlying()&pauseBit) || (expected.menuFlags.underlying()&onStackBit))return false;
    for(const auto& entry:ui_->menuStack)if(entry.get()==&expected)return false;
    if(!policy_.arm(generation))return false;
    menu_=RE::GPtr<RE::IMenu>(&expected);name_=name;
    return true;
}
bool OwnedInventoryClose::armUnpublishedBeforeClear(std::uint64_t generation,RE::IMenu& expected,
    const RE::BSFixedString& name,std::uintptr_t creatorCallerReturn) {
    const LastError error;
    if(!registered_ || !context(true) || retirement_.blocksArming() || policy_.generation() ||
       creatorCallerReturn!=imageBase_+0xF1ADB0 || name!=std::string_view("InventoryMenu"))return false;
    RE::BSSpinLockGuard sourceLock(source()->lock);
    if(source()->notifying || source()->sinks.empty() || source()->sinks.front()!=this)return false;
    bool emptyEntry{};
    for(const auto& entry:ui_->menuMap)if(entry.first==name){emptyEntry=!entry.second.menu;break;}
    if(!emptyEntry || !(expected.menuFlags.underlying()&pauseBit) || (expected.menuFlags.underlying()&onStackBit))return false;
    for(const auto& entry:ui_->menuStack)if(entry.get()==&expected)return false;
    if(!policy_.arm(generation))return false;
    // AddRef through GPtr, never adopt/consume the creator's original reference.
    menu_=RE::GPtr<RE::IMenu>(&expected);name_=name;unpublished_=true;
    return true;
}
bool OwnedInventoryClose::recordOwnedClear(std::uint64_t generation) {
    const LastError error;
    if(!context(true))return false;
    auto* events=source();
    RE::BSSpinLockGuard sourceLock(events->lock);
    if(events->notifying || events->sinks.empty() || events->sinks.front()!=this)return false;
    const auto current=facts(true);
    bool candidate=current.offStackOwned();
    if(unpublished_ && current.offStackRetained()){
        bool emptyEntry{};
        for(const auto& entry:ui_->menuMap)if(entry.first==name_){emptyEntry=!entry.second.menu;break;}
        candidate=emptyEntry;
    }
    return candidate && !current.paused && policy_.recordOwnedClear(generation);
}
RE::BSEventNotifyControl OwnedInventoryClose::ProcessEvent(const RE::MenuOpenCloseEvent* event,Source* events) {
    const LastError error;
    if(!event || events!=source() || !context(false) || event->opening || event->menuName!=name_)return RE::BSEventNotifyControl::kContinue;
    const auto* eventOwner=reinterpret_cast<volatile const std::uint32_t*>(reinterpret_cast<std::uintptr_t>(events)+0x48);
    if(eventOwner[0]!=GetCurrentThreadId() || !eventOwner[1] || !events->notifying)return RE::BSEventNotifyControl::kContinue;
    const auto current=facts(true);
    if(policy_.acceptsClose(policy_.generation(),current)){
        if(!current.paused)menu_->menuFlags=static_cast<RE::IMenu::Flag>(menu_->menuFlags.underlying()|pauseBit);
        policy_.recordClosed();
    }
    // No ref copy/reset, count mutation, wait, queue, event or recursive PM.
    return RE::BSEventNotifyControl::kContinue;
}
bool OwnedInventoryClose::repairOffStackOnMain(std::uint64_t generation) {
    const LastError error;
    if(!context(true))return false;
    RE::BSSpinLockGuard sourceLock(source()->lock);
    if(source()->notifying)return false;
    const auto current=facts(true);
    if(!policy_.acceptsMainRepair(generation,current))return false;
    if(!current.paused)menu_->menuFlags=static_cast<RE::IMenu::Flag>(menu_->menuFlags.underlying()|pauseBit);
    policy_.recordMainRepair();
    return policy_.verifyOnMain(generation,facts(true));
}
bool OwnedInventoryClose::verifyClosedOnMain(std::uint64_t generation) {
    const LastError error;
    return context(true) && policy_.verifyOnMain(generation,facts(true));
}
bool OwnedInventoryClose::retireAfterExternalDrainOnMain(std::uint64_t generation) {
    const LastError error;
    if(!context(true) || retirement_.blocksArming())return false;
    RE::BSSpinLockGuard sourceLock(source()->lock);
    if(source()->notifying || retiredMenu_ || !retiredName_.empty() ||
       !policy_.mayRetire(generation,facts(true)))return false;
    if(!retirement_.reserve())return false;
    retiredGeneration_=generation;
    // Destinations are empty: these moves drop no native reference.
    retiredMenu_=std::move(menu_);retiredName_=std::move(name_);
    policy_.release();unpublished_=false;
    return true;
}
bool OwnedInventoryClose::releaseRetiredOnMain(std::uint64_t generation) {
    const LastError error;
    const auto thread=GetCurrentThreadId();
    if(!mainThread_ || thread!=mainThread_ || !generation || generation!=retiredGeneration_ ||
       !imageBase_ || !ui_)return false;
    const auto singleton=imageBase_+uiSingletonRva;
    const auto* cs=reinterpret_cast<volatile const CRITICAL_SECTION*>(imageBase_+globalCsRva);
    if(!readable(reinterpret_cast<void*>(singleton),sizeof(RE::UI*)) ||
       !readable(const_cast<const CRITICAL_SECTION*>(cs),sizeof(CRITICAL_SECTION)) ||
       !readable(ui_,0x160) || *reinterpret_cast<RE::UI* volatile const*>(singleton)!=ui_)return false;
    const auto* uiOwner=reinterpret_cast<volatile const std::uint32_t*>(reinterpret_cast<std::uintptr_t>(ui_)+0x158);
    const auto* eventOwner=reinterpret_cast<volatile const std::uint32_t*>(reinterpret_cast<std::uintptr_t>(source())+0x48);
    if(reinterpret_cast<std::uintptr_t>(cs->OwningThread)==thread || uiOwner[0]==thread || eventOwner[0]==thread)return false;
    // The exact ordered/drop/reentry sequence is tested with owned callables.
    // Failure stays latched; the resident record has no CRT native destructor.
    return retirement_.attemptRelease([&]{retiredMenu_.reset();},[&]{
        retiredName_=RE::BSFixedString{};retiredGeneration_=0;
    });
}
bool OwnedInventoryClose::releaseAfterExternalDrainOnMain(std::uint64_t generation) {
    const LastError error;
    if(!context(true) || retirement_.blocksArming())return false;
    {
        RE::BSSpinLockGuard sourceLock(source()->lock);
        if(source()->notifying || !policy_.mayRelease(generation,facts(true)))return false;
    } // Drop the event-source lock BEFORE releasing native references.
    // External drain is a required calling contract, not an assertion accepted
    // from a boolean. This component neither creates nor proves that fence.
    policy_.release();menu_.reset();name_=RE::BSFixedString{};unpublished_=false;
    return true;
}
}
