#pragma once
#include <Windows.h>
#include "normal_phase.hpp"

namespace soulsInventory {
// Thin product seams. Originals execute once, with original arguments/results;
// only scalar observations are recorded. No engine function is moved yet.
// Gate replacement returns the very byte used by the original branch. Wrapping
// the entire job and then letting it read the gate again would not establish
// which gate value actually selected the native block.
inline std::uint8_t forwardGate(NormalPhase& phase, std::uint32_t thread,
                                std::uint64_t serving, std::uint32_t currentMode,
                                std::uint8_t originalGate) noexcept {
    const auto incoming = GetLastError();
    phase.job(phase.activeEpoch(), thread, serving, currentMode, originalGate);
    SetLastError(incoming);
    return originalGate;
}
template<class Original>
void forwardStart(NormalPhase& phase, std::uint32_t thread, std::uint64_t frame,
                  std::uint64_t serving, std::uint64_t finish, std::uint32_t beforeMode,
                  Original original) {
    const auto incoming = GetLastError();
    phase.begin(thread, frame, serving, finish, beforeMode);
    SetLastError(incoming);
    original();
}

template<class Original>
auto forwardJob(NormalPhase& phase, std::uint32_t thread, std::uint64_t serving,
                std::uint32_t currentMode, std::uint8_t gate, Original original) {
    const auto incoming = GetLastError();
    phase.job(phase.activeEpoch(), thread, serving, currentMode, gate);
    SetLastError(incoming);
    return original(); // Includes original body and original completion tail.
}

template<class Original>
DWORD forwardWait(NormalPhase& phase, std::uint32_t thread, HANDLE handle,
                  DWORD milliseconds, BOOL alertable, Original original) {
    const auto epoch = phase.activeEpoch();
    const auto result = original(handle, milliseconds, alertable);
    const auto outgoing = GetLastError();
    phase.waited(epoch, thread, reinterpret_cast<std::uintptr_t>(handle), milliseconds, alertable != FALSE, result);
    SetLastError(outgoing);
    return result;
}

template<class Original>
Result forwardLate(NormalPhase& phase, std::uint32_t thread, std::uint64_t frame,
                   void* originalArgument, Original original) {
    original(originalArgument);
    const auto outgoing = GetLastError();
    const auto result = phase.close(thread, frame);
    SetLastError(outgoing);
    return result;
}
}
