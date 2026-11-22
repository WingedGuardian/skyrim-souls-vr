#pragma once
#include <atomic>
#include <cstdint>

namespace soulsInventory::native {
enum class FactoryPublication {off,refused,foreign,attempted,installed};
// Original exceptions remain outside the admission catch. This sequence is also
// used with plain pointer values/error scalars; no synthetic engine object.
template<class Factory,class Error,class GetError,class SetError,class Admit,class Failed>
auto forwardInventoryCreator(Factory original,Error incoming,GetError getError,
    SetError setError,Admit admit,Failed failed) {
    setError(incoming);
    auto result=original();
    const auto outgoing=getError();
    try{if(result)admit(result);}catch(...){failed();}
    setError(outgoing);
    return result;
}
// The SAME conditional publication sequence is used with the real locked native
// entry and with plain function pointers in the standalone policy fixture.
template<class Creator>
FactoryPublication publishInventoryFactory(bool requested,Creator expected,Creator wrapper,
    Creator& slot,std::atomic<Creator>& saved,bool& attempted) noexcept {
    static_assert(std::atomic_ref<Creator>::is_always_lock_free);
    if(!requested)return FactoryPublication::off;
    if(attempted || !expected || !wrapper || expected==wrapper)return FactoryPublication::refused;
    std::atomic_ref<Creator> current(slot);
    if(current.load()!=expected)return FactoryPublication::foreign;
    saved.store(expected,std::memory_order_release); // Before wrapper publication.
    attempted=true; // Immutable binding even if another writer wins the CAS.
    if(!current.compare_exchange_strong(expected,wrapper))return FactoryPublication::foreign;
    return FactoryPublication::installed;
}
struct PauseClearResult {
    bool claimed{},armed{},changed{},committed{},rolledBack{},cancelled{},exception{};
};
// A known same-generation restoration followed by native cached Show is a
// paused fallback. This never authorizes an on-stack bit/count mutation.
inline bool acknowledgesPausedReopen(bool identity,bool mapped,bool flagOnStack,
    bool stackContains,bool paused,std::uint32_t count,bool closedEvent,bool mainRepair) noexcept {
    return identity && mapped && flagOnStack && stackContains && paused && count && (closedEvent || mainRepair);
}
// A later successful wait may support UI-only fault cleanup, but must NEVER
// revive ref/recovery admission after an expected failed/missing native fence.
inline bool inventoryCleanupFenceAllowed(bool currentFence,std::uint32_t stickyFaults,
    std::uint32_t nativeFenceFault) noexcept {
    return currentFence && !(stickyFaults&nativeFenceFault);
}
// No engine state is invented by this policy. Rollback precedes cancellation;
// native callers provide the actual qualified owner/flag/ref operations.
template<class Claim,class Arm,class Clear,class Record,class Rollback,class Cancel>
PauseClearResult attemptInventoryClear(bool requested,bool eligible,Claim claim,Arm arm,
    Clear clear,Record record,Rollback rollback,Cancel cancel) noexcept {
    PauseClearResult result{};
    if(!requested || !eligible)return result;
    try {
        result.claimed=claim();
        if(result.claimed){
            result.armed=arm();
            if(result.armed){
                clear(result.changed);
                if(result.changed)result.committed=record();
            }
        }
    }catch(...){result.exception=true;}
    if(result.committed)return result;
    if(result.changed){try{result.rolledBack=rollback();}catch(...){result.exception=true;}}
    if(result.claimed && (!result.changed || result.rolledBack)){
        try{result.cancelled=cancel();}catch(...){result.exception=true;}
    }
    return result;
}
}
