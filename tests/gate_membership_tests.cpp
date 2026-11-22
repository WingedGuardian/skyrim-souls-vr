// Exercises skyui_gate.cpp's read-only SkyrimVRTools callback-list walk against a real MSVC
// std::unordered_set placed where SkyrimVRTools keeps its set (manager+0x28).
#include "skyui_gate.cpp"
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <unordered_set>

static int checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

namespace {
using skyuiGate::Callback;
bool a(vr::TrackedDeviceIndex_t, const vr::VRControllerState_t*, std::uint32_t, vr::VRControllerState_t*) { return true; }
bool b(vr::TrackedDeviceIndex_t, const vr::VRControllerState_t*, std::uint32_t, vr::VRControllerState_t*) { return false; }
bool c(vr::TrackedDeviceIndex_t, const vr::VRControllerState_t* s, std::uint32_t, vr::VRControllerState_t*) { return s != nullptr; }

struct FakeManager {
    void* vtable{};
    std::uintptr_t fields[4]{};
    std::unordered_set<Callback> callbacks;
};
}  // namespace

int main() {
    using skyuiGate::Member;
    using skyuiGate::membershipRaw;
    static_assert(offsetof(FakeManager, callbacks) == 0x28);
    FakeManager m;
    CHECK(membershipRaw(&m, a) == Member::absent);  // empty set
    m.callbacks.insert(a);
    m.callbacks.insert(b);
    CHECK(membershipRaw(&m, a) == Member::present);
    CHECK(membershipRaw(&m, b) == Member::present);
    CHECK(membershipRaw(&m, c) == Member::absent);
    m.callbacks.erase(a);  // what UnregisterControllerStateCB does
    CHECK(membershipRaw(&m, a) == Member::absent);
    CHECK(membershipRaw(&m, b) == Member::present);
    for (int i = 0; i < 40; ++i) m.callbacks.insert(reinterpret_cast<Callback>(std::uintptr_t{0x1000} + 16u * static_cast<unsigned>(i)));  // force rehash
    CHECK(membershipRaw(&m, b) == Member::present);
    CHECK(membershipRaw(&m, reinterpret_cast<Callback>(std::uintptr_t{0x1000} + 16u * 39u)) == Member::present);
    CHECK(membershipRaw(&m, a) == Member::absent);

    // A layout the walk does not recognise must give "unknown", never a wrong answer or a crash.
    auto* raw = reinterpret_cast<unsigned char*>(&m);
    auto& size = *reinterpret_cast<std::uint64_t*>(raw + 0x38);
    const auto realSize = size;
    size = realSize + 1;
    CHECK(membershipRaw(&m, b) == Member::unknown);  // count disagrees with size
    size = 65;
    CHECK(membershipRaw(&m, b) == Member::unknown);  // implausible size
    size = realSize;
    auto& head = *reinterpret_cast<std::uintptr_t*>(raw + 0x30);
    const auto realHead = head;
    head = 0;
    CHECK(membershipRaw(&m, b) == Member::unknown);  // null head
    head = 0x10;
    CHECK(membershipRaw(&m, b) == Member::unknown);  // unreadable head (SEH)
    head = realHead;
    CHECK(membershipRaw(&m, b) == Member::present);  // restored
    std::printf("%d SkyrimVRTools membership checks passed\n", checks);
    return 0;
}
