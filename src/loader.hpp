#pragma once
#include <cstdint>
namespace soulsLoader {
enum class Phase:std::uint32_t {fresh,loading,loaded,refused};
enum class Why:std::uint32_t {none,argument,editor,runtime,skse,interfacePointer,configIo,configValue,unsupportedGameplay,messaging,registration,exception};
struct Snapshot {
    std::uint32_t bytes{sizeof(Snapshot)},version{1},phase{},why{},queryCalls{},loadCalls{},registrations{},lifecycleMask{},lifecycleCalls{},ignored{},duplicates{},configPresent{},runtime{},skse{};
};
static_assert(sizeof(Snapshot)==56);
}
