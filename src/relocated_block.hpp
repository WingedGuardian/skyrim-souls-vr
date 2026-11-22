#pragma once
#include "normal_phase.hpp"
#include "owned_ui_drain.hpp"
#include <utility>

namespace soulsInventory {
// Offline candidate for the next product revision. Native wrappers must forward
// start/wait/counter and always retain the original job completion tail.
struct BlockResult { Result phase; bool executed{}; };
class RelocatedBlock {
    NormalPhase phase_;
    OwnedUiDrain<> drain_;
    std::atomic<std::uint64_t> deferred_{};
    std::atomic<bool> executing_{}, healthy_{true};
public:
    bool healthy() const noexcept { return healthy_.load() && drain_.state().healthy; }
    OwnedUiDrain<>& drain() noexcept {return drain_;}
    void fail() noexcept {healthy_=false;drain_.fail();}
    std::uint64_t begin(std::uint32_t thread, std::uint64_t frame,
                        std::uint64_t serving, std::uint64_t finish,
                        std::uint32_t mode) noexcept {
        if (executing_.load()) { healthy_=false;drain_.fail(); return 0; }
        return phase_.begin(thread,frame,serving,finish,mode);
    }
    // Called at the original CMP seam. Nonzero still goes through the native
    // branch to its completion tail. No borrowed arguments cross the fence.
    std::uint8_t gate(std::uint32_t thread, std::uint64_t serving,
                      std::uint32_t mode, std::uint8_t original) noexcept {
        const auto epoch=phase_.activeEpoch();
        if (!epoch) return original;
        const bool valid=phase_.job(epoch,thread,serving,mode,original);
        if (!valid) { healthy_=false;drain_.fail(); return original; }
        if (original || !healthy()) return original;
        std::uint64_t empty{};
        if (!deferred_.compare_exchange_strong(empty,epoch)) {
            healthy_=false;drain_.fail(); return original;
        }
        return 1; // Suppress only the normal block; keep native completion.
    }
    void waited(std::uint32_t thread, std::uint64_t handle,
                std::uint32_t milliseconds, bool alertable,
                std::uint32_t result) noexcept {
        phase_.waited(phase_.activeEpoch(),thread,handle,milliseconds,alertable,result);
    }
    template<class Messages,class Movies,class Console,class Execute>
    BlockResult late(std::uint32_t thread,std::uint64_t frame,
                bool nativeReplayAllowed,Messages messages,Movies movies,Console console,Execute execute) {
        const auto result=phase_.close(thread,frame);
        if (result.outcome==Outcome::outsideNormalFrame) return {result,false};
        if (result.outcome==Outcome::refused) { healthy_=false;drain_.fail(); return {result,false}; }
        const auto ticket=deferred_.exchange(0);
        if (!ticket) return {result,false}; // Native gate skipped, or forwarding fallback.
        if (ticket!=result.epoch || result.outcome!=Outcome::normalBlockObserved || !healthy()) {
            healthy_=false;drain_.fail(); return {result,false};
        }
        // Consume before invoking synchronous callbacks: reentry cannot replay.
        if(!nativeReplayAllowed){healthy_=false;drain_.fail();return {result,false};}
        const auto main=drain_.beginMain(thread);
        if(!main){healthy_=false;drain_.fail();return {result,false};}
        executing_=true;
        struct Finish {
            RelocatedBlock& owner; UiMainToken token; std::uint32_t thread;
            ~Finish(){if(!owner.drain_.endMain(token,thread))owner.healthy_=false;owner.executing_=false;}
        } resetExecuting{*this,main,thread};
        try {
            if(!messages()){healthy_=false;drain_.fail();return {result,false};}
            movies(); execute(console());
        } catch (...) { healthy_=false;drain_.fail(); throw; }
        return {result,true};
    }
};
}
