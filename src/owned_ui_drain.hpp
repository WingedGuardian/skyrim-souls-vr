#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace soulsInventory {
// Pure policy inputs are not native evidence. No engine call/lock/wait occurs
// under the short bookkeeping lock. IDs are not native scheduler generations.
enum class DrainFault : std::uint32_t {
    none=0, mainRoute=1, mainOverlap=2, mainReentry=4, tailRoute=8,
    duplicateGate=16, duplicateTail=32, capacity=64, exhausted=128
};
struct UiOwnerToken {
    std::uintptr_t identity{};
    std::uint64_t generation{};
    friend bool operator==(const UiOwnerToken&,const UiOwnerToken&)=default;
    explicit operator bool() const noexcept{return identity && generation;}
};
struct UiTailToken {
    std::uint64_t invocation{};
    std::uint32_t producer{};
    std::uintptr_t gateCookie{};
    friend bool operator==(const UiTailToken&,const UiTailToken&)=default;
    explicit operator bool() const noexcept{return invocation && producer && gateCookie;}
};
struct UiMainToken {
    std::uint64_t generation{};
    std::uint32_t thread{};
    bool recovery{};
    friend bool operator==(const UiMainToken&,const UiMainToken&)=default;
    explicit operator bool() const noexcept{return generation && thread;}
};
struct UiGateAdmission {UiTailToken token{};bool nativeBody{};};
enum class SafeMenuState {unresolved, pausedOnStack, pausedOffStack, absentFromMapAndStack};
struct UiDrainState {
    bool healthy{},forceSuppression{},untracked{},mainActive{};
    std::uint64_t issued{};
    std::size_t pending{},nativeBodies{};
    std::uint32_t mainThread{};
    UiOwnerToken owner{};
    std::uint32_t faults{};
};

template<std::size_t Capacity=64>
class OwnedUiDrain {
    static_assert(Capacity>0);
    struct Slot {UiTailToken token{};bool nativeBody{},done{};};
    mutable std::atomic_flag lock_=ATOMIC_FLAG_INIT;
    struct Guard {
        std::atomic_flag& flag;
        explicit Guard(std::atomic_flag& value) noexcept:flag(value){while(flag.test_and_set(std::memory_order_acquire)) {}}
        ~Guard(){flag.clear(std::memory_order_release);}
    };
    std::array<Slot,Capacity> slots_{};
    std::uint64_t issued_{},ownerGeneration_{},mainGeneration_{};
    std::size_t pending_{},nativeBodies_{};
    std::uint32_t mainThread_{},faults_{};
    bool healthy_{true},force_{},transition_{},untracked_{};
    UiOwnerToken owner_{};
    UiMainToken main_{};
    void refresh() noexcept {
        if(!owner_ && !pending_ && !main_ && !untracked_)transition_=false;
        force_=static_cast<bool>(owner_) || transition_ || static_cast<bool>(main_);
    }
    void refuse(DrainFault why,bool unknown=true) noexcept {
        healthy_=false;untracked_=untracked_ || unknown;
        faults_|=static_cast<std::uint32_t>(why);refresh();
    }
public:
    static constexpr std::uintptr_t tailCookieDelta=0x30;
    // At the physical ordinary gate, BEFORE native body admission. An invalid
    // inactive token preserves native behavior but prevents future Main/unpause.
    UiGateAdmission enter(std::uint32_t thread,std::uintptr_t cookie,bool wantsNativeBody) noexcept {
        Guard guard(lock_);
        auto reject=[&](DrainFault why){refuse(why);return UiGateAdmission{{},wantsNativeBody && !force_};};
        if(!thread || !cookie || cookie>std::numeric_limits<std::uintptr_t>::max()-tailCookieDelta)return reject(DrainFault::tailRoute);
        for(const auto& item:slots_)
            if(item.token && !item.done && item.token.producer==thread && item.token.gateCookie==cookie)return reject(DrainFault::duplicateGate);
        if(issued_==std::numeric_limits<std::uint64_t>::max())return reject(DrainFault::exhausted);
        Slot* available{};
        for(auto& item:slots_)if(!item.token || item.done){available=&item;break;}
        if(!available)return reject(DrainFault::capacity);
        const UiTailToken token{++issued_,thread,cookie};
        const bool nativeBody=wantsNativeBody && !force_;
        *available=Slot{token,nativeBody,false};++pending_;
        if(nativeBody)++nativeBodies_;
        return {token,nativeBody};
    }
    // AFTER that invocation's original local tail returns. The adapter supplies
    // actual TID/stack provenance and preserves native raw return and LastError.
    bool complete(UiTailToken token,std::uint32_t thread,std::uintptr_t tailCookie) noexcept {
        Guard guard(lock_);
        if(!token || token.producer!=thread || token.gateCookie>std::numeric_limits<std::uintptr_t>::max()-tailCookieDelta || token.gateCookie+tailCookieDelta!=tailCookie){refuse(DrainFault::tailRoute);return false;}
        for(auto& item:slots_)if(item.token.invocation==token.invocation){
            if(item.token!=token){refuse(DrainFault::tailRoute);return false;}
            if(item.done){refuse(DrainFault::duplicateTail);return false;}
            item.done=true;--pending_;if(item.nativeBody)--nativeBodies_;
            refresh();return true;
        }
        refuse(DrainFault::tailRoute);return false;
    }
    // A failed begin NEVER authorizes the Main body. Main TID must be validated
    // independently by the adapter; model caller-supplied numbers are not proof.
    UiMainToken beginMain(std::uint32_t thread) noexcept {
        Guard guard(lock_);
        if(!thread || (mainThread_ && mainThread_!=thread)){refuse(DrainFault::mainRoute);return {};}
        if(main_){refuse(DrainFault::mainReentry,false);return {};}
        if(nativeBodies_){refuse(DrainFault::mainOverlap,false);return {};}
        if(!healthy_ || untracked_)return {};
        if(mainGeneration_==std::numeric_limits<std::uint64_t>::max()){refuse(DrainFault::exhausted);return {};}
        mainThread_=thread;main_={++mainGeneration_,thread,false};refresh();return main_;
    }
    // A distinct tracked recovery body after normal execution has unwound.
    // No unresolved entry may be treated as quiescent. No unpause admission is
    // possible in this unhealthy recovery guard, even during its callbacks.
    UiMainToken beginRecovery(std::uint32_t thread) noexcept {
        Guard guard(lock_);
        if(!mainThread_)return {};
        if(!thread || thread!=mainThread_){refuse(DrainFault::mainRoute);return {};}
        if(healthy_ || main_ || nativeBodies_ || pending_ || untracked_ || (!owner_ && !transition_))return {};
        if(mainGeneration_==std::numeric_limits<std::uint64_t>::max()){refuse(DrainFault::exhausted);return {};}
        main_={++mainGeneration_,thread,true};refresh();return main_;
    }
    bool endMain(UiMainToken token,std::uint32_t thread) noexcept {
        Guard guard(lock_);
        if(!token || token!=main_ || thread!=mainThread_ || token.thread!=thread){refuse(DrainFault::mainRoute);return false;}
        main_={};refresh();return true;
    }
    // BEFORE clearing our menu pause bit, inside an admitted normal Main body.
    // Pending suppressed tails are allowed; active native bodies are not.
    UiOwnerToken claim(std::uintptr_t identity,std::uint32_t thread) noexcept {
        Guard guard(lock_);
        if(!identity || !main_ || main_.recovery || thread!=mainThread_ || !healthy_ || untracked_ || nativeBodies_ || owner_ || ownerGeneration_==std::numeric_limits<std::uint64_t>::max())return {};
        owner_={identity,++ownerGeneration_};transition_=true;refresh();return owner_;
    }
    void fail() noexcept {Guard guard(lock_);healthy_=false;refresh();}
    // Native witness only: acquire it on validated Main under qualified CS->UI
    // locking, with fresh stable ownership/map/stack/lifetime and pause evidence.
    bool confirmSafe(UiOwnerToken token,SafeMenuState state,std::uint32_t count,std::uint32_t thread) noexcept {
        Guard guard(lock_);
        if(!thread || thread!=mainThread_){refuse(DrainFault::mainRoute);return false;}
        const bool known=state==SafeMenuState::pausedOnStack || state==SafeMenuState::pausedOffStack || state==SafeMenuState::absentFromMapAndStack;
        if(!token || token!=owner_ || !known || (state==SafeMenuState::pausedOnStack && !count))return false;
        owner_={};refresh();return true;
    }
    UiDrainState state() const noexcept {
        Guard guard(lock_);return {healthy_,force_,untracked_,static_cast<bool>(main_),issued_,pending_,nativeBodies_,mainThread_,owner_,faults_};
    }
};
// Still unqualified here: physical gate/tail ABI/thread lifetime; original raw
// return/LastError; Mode2 transition/fence; engine lock ordering/strong-reference
// lifetime; pause witness/Hide effect. No engine object, flag or count is changed.
}
