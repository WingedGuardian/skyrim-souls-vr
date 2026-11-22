#pragma once
#include <atomic>
#include <cstdint>
#include <limits>

namespace soulsInventory::native {
enum NativeFenceFault : std::uint32_t {
    fenceRoute=1, fenceIdentity=2, fenceDuplicate=4, fenceMode=8,
    fenceWaitContract=16, fenceWaitFailed=32, fenceMissingWait=64, fenceExhausted=128
};
struct NativeFenceTicket {
    bool present{},valid{};
    std::uint64_t sequence{};
    std::uintptr_t frame{},serving{},finish{};
    std::uint32_t mainThread{},waitCount{},waitResult{0xFFFFFFFFu},faults{};
};
// Scalar observation only. Native hook callers must supply actual intrinsic
// return/stack addresses, TID, current Serving fields and the real wait result.
// This is NOT an independent native scheduler generation or an all-world fence.
class NativeFrameFence {
    mutable std::atomic_flag lock_=ATOMIC_FLAG_INIT;
    struct Guard {
        std::atomic_flag& flag;
        explicit Guard(std::atomic_flag& f):flag(f){while(flag.test_and_set(std::memory_order_acquire)){}}
        ~Guard(){flag.clear(std::memory_order_release);}
    };
    std::uintptr_t base_{};
    std::uint32_t main_{};
    std::uint64_t sequence_{};
    NativeFenceTicket current_{};
public:
    static constexpr std::uintptr_t startReturnRva=0x5BAE0D;
    // The six-byte original IAT CALL becomes CALL rel32 + NOP. The hook sees
    // the five-byte CALL's return address, BEFORE that retained padding NOP.
    static constexpr std::uintptr_t waitReturnRva=0x57CBCE;
    static constexpr std::uintptr_t lateReturnRva=0x5BB1D5;
    [[nodiscard]] bool configure(std::uintptr_t imageBase,std::uint32_t validatedMain) noexcept {
        Guard guard(lock_);
        if(base_ || !imageBase || !validatedMain || imageBase>std::numeric_limits<std::uintptr_t>::max()-lateReturnRva)return false;
        base_=imageBase;main_=validatedMain;return true;
    }
    [[nodiscard]] bool begin(std::uint32_t thread,std::uintptr_t frame,std::uintptr_t callerReturn,
        std::uintptr_t serving,std::uintptr_t finish,std::uint32_t beforeMode) noexcept {
        Guard guard(lock_);
        if(!base_)return false;
        if(current_.present){current_.faults|=fenceDuplicate;current_.valid=false;return false;}
        // A native mode1 start legitimately early-outs while another mode is
        // active. No observation is created; the next late site cannot reuse one.
        if(beforeMode!=0)return false;
        current_.present=true;current_.mainThread=main_;current_.frame=frame;
        current_.serving=serving;current_.finish=finish;
        if(thread!=main_ || callerReturn!=base_+startReturnRva)current_.faults|=fenceRoute;
        if(!frame || !serving || !finish)current_.faults|=fenceIdentity;
        if(sequence_==std::numeric_limits<std::uint64_t>::max())current_.faults|=fenceExhausted;
        else current_.sequence=++sequence_;
        return current_.faults==0;
    }
    void waited(std::uint32_t thread,std::uintptr_t callerReturn,std::uintptr_t serving,
        std::uintptr_t currentFinish,std::uint32_t modeBeforeNativeJoinReset,
        std::uintptr_t handle,std::uint32_t milliseconds,bool alertable,std::uint32_t result) noexcept {
        Guard guard(lock_);
        if(!current_.present)return;
        if(thread!=main_ || callerReturn!=base_+waitReturnRva)current_.faults|=fenceRoute;
        if(serving!=current_.serving || currentFinish!=current_.finish || handle!=current_.finish)current_.faults|=fenceIdentity;
        if(modeBeforeNativeJoinReset!=1)current_.faults|=fenceMode;
        if(milliseconds!=0xFFFFFFFFu || alertable)current_.faults|=fenceWaitContract;
        if(current_.waitCount)current_.faults|=fenceDuplicate;
        if(current_.waitCount==std::numeric_limits<std::uint32_t>::max())current_.faults|=fenceExhausted;
        else ++current_.waitCount;
        current_.waitResult=result;
        if(result!=0)current_.faults|=fenceWaitFailed;
    }
    // Consume exactly once at this frame's late site, before normal UI replay.
    // A foreign/nested late call cannot steal an outer observation, but latches
    // a refusal into it. Legitimately ineligible frames return present=false.
    [[nodiscard]] NativeFenceTicket takeAtLate(std::uint32_t thread,std::uintptr_t frame,
        std::uintptr_t callerReturn) noexcept {
        Guard guard(lock_);
        if(!current_.present)return {};
        if(thread!=main_ || frame!=current_.frame || callerReturn!=base_+lateReturnRva){
            current_.faults|=fenceRoute;current_.valid=false;return current_;
        }
        if(!current_.waitCount)current_.faults|=fenceMissingWait;
        auto result=current_;result.valid=result.faults==0 && result.waitCount==1 && result.waitResult==0;
        current_={};return result;
    }
};
}
