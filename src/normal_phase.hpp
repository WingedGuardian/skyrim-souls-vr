#pragma once
#include <atomic>
#include <cstdint>
#include <limits>

// Product-owned normal-frame evidence. This component never calls, suppresses,
// defers or replays an engine function. Native enablement remains separate.
namespace soulsInventory {
enum class Phase : std::uint32_t { idle, opening, armed, producing, produced, skipped, recordingWait, waited, waitedSkipped, closing };
enum Fault : std::uint32_t {
    overlap = 1, identity = 2, duplicate = 4, mode = 8, waitContract = 16,
    waitFailed = 32, missingProducer = 64, missingWait = 128, producerBusy = 256
};
enum class Outcome : std::uint32_t { outsideNormalFrame, normalBlockObserved, nativeGateSkipped, refused };
struct Result {
    Outcome outcome{Outcome::outsideNormalFrame};
    std::uint32_t faults{}, mainThread{}, producerThread{}, waitResult{0xFFFFFFFFu};
    std::uint64_t epoch{};
};

class NormalPhase {
    std::atomic<Phase> phase_{Phase::idle};
    std::atomic<std::uint64_t> epoch_{}, frame_{}, serving_{}, finish_{};
    std::atomic<std::uint32_t> main_{}, producer_{}, faults_{}, waits_{}, waitResult_{0xFFFFFFFFu};
    void fault(std::uint32_t value) noexcept { faults_.fetch_or(value); }
public:
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(std::atomic<Phase>::is_always_lock_free);

    // Called BEFORE forwarding the exact Main normal-start call. This site,
    // rather than a late GameIsPaused query, supplies original DIL eligibility.
    std::uint64_t begin(std::uint32_t thread, std::uint64_t frame,
                        std::uint64_t serving, std::uint64_t finish,
                        std::uint32_t beforeMode) noexcept {
        if (!thread || !frame || !serving || !finish || beforeMode != 0) return 0;
        Phase expected = Phase::idle;
        if (!phase_.compare_exchange_strong(expected, Phase::opening)) { fault(overlap); return 0; }
        const auto prior = epoch_.load();
        if (prior == std::numeric_limits<std::uint64_t>::max()) {
            fault(overlap); phase_.store(Phase::idle); return 0;
        }
        frame_ = frame; serving_ = serving; finish_ = finish; main_ = thread;
        // Faults latch for process lifetime; a later clean frame must not hide
        // overlap, foreign context or incomplete evidence from this run.
        producer_ = 0; waits_ = 0; waitResult_ = 0xFFFFFFFFu;
        epoch_ = prior + 1;
        phase_.store(Phase::armed); // Release publication before native start can wake a worker.
        return prior + 1;
    }

    std::uint64_t activeEpoch() const noexcept {
        const auto state = phase_.load();
        return state == Phase::armed || state == Phase::producing || state == Phase::produced ||
               state == Phase::skipped || state == Phase::recordingWait ||
               state == Phase::waited || state == Phase::waitedSkipped ? epoch_.load() : 0;
    }

    // Only captures scalar context; the caller still executes the original job
    // and its tail unchanged in the product's forwarding-only mode.
    bool job(std::uint64_t epoch, std::uint32_t thread, std::uint64_t serving,
             std::uint32_t currentMode, std::uint8_t originalGate) noexcept {
        Phase expected = Phase::armed;
        if (!phase_.compare_exchange_strong(expected, Phase::producing)) {
            if (expected != Phase::idle && expected != Phase::closing) fault(duplicate);
            return false;
        }
        if (!epoch || epoch != epoch_.load() || !thread || serving != serving_.load()) fault(identity);
        if (currentMode != 1) fault(mode);
        producer_ = thread;
        phase_.store(originalGate == 0 ? Phase::produced : Phase::skipped);
        return faults_.load() == 0;
    }

    // Called AFTER the actual existing mode-1 wait returns. Never manufacture a
    // successful fence from current-mode becoming zero or from a separate wait.
    void waited(std::uint64_t epoch, std::uint32_t thread, std::uint64_t handle,
                std::uint32_t milliseconds, bool alertable, std::uint32_t result) noexcept {
        auto state = phase_.load();
        if (state == Phase::idle || state == Phase::opening || state == Phase::closing) return;
        const bool skipped = state == Phase::skipped;
        if (state != Phase::produced && state != Phase::skipped) {
            fault(state == Phase::armed || state == Phase::producing ? missingProducer : duplicate);
            return;
        }
        // Serialize this writer with close/reopen. Otherwise a delayed result
        // could be published into the next epoch after close reset its fields.
        if (!phase_.compare_exchange_strong(state, Phase::recordingWait)) { fault(waitContract); return; }
        if (!epoch || epoch != epoch_.load() || thread != main_.load() || handle != finish_.load()) {
            fault(identity);
        }
        if (milliseconds != 0xFFFFFFFFu || alertable) fault(waitContract);
        if (waits_.fetch_add(1) != 0) fault(duplicate);
        waitResult_ = result;
        if (result != 0) fault(waitFailed); // WAIT_OBJECT_0, not arbitrary nonfailure.
        phase_.store(skipped ? Phase::waitedSkipped : Phase::waited);
    }

    // Exact Main-frame cookie prevents a nested/foreign late hook from consuming
    // an outer frame. Close admission BEFORE reading the completed observation.
    Result close(std::uint32_t thread, std::uint64_t frame) noexcept {
        auto state = phase_.load();
        if (state == Phase::idle) return {};
        if (thread != main_.load() || frame != frame_.load()) {
            fault(identity); return {Outcome::refused, faults_.load()};
        }
        for (;;) {
            if (state == Phase::opening || state == Phase::producing || state == Phase::recordingWait || state == Phase::closing) {
                fault(producerBusy); return {Outcome::refused, faults_.load()};
            }
            if (phase_.compare_exchange_weak(state, Phase::closing)) break;
            if (state == Phase::idle) return {};
        }
        if (state != Phase::produced && state != Phase::skipped && state != Phase::waited && state != Phase::waitedSkipped) fault(missingProducer);
        if (waits_.load() != 1) fault(missingWait);
        Result result{Outcome::refused, faults_.load(), main_.load(), producer_.load(), waitResult_.load(), epoch_.load()};
        if (!result.faults) result.outcome = state == Phase::waitedSkipped ? Outcome::nativeGateSkipped : Outcome::normalBlockObserved;
        phase_.store(Phase::idle);
        return result;
    }
};
}
