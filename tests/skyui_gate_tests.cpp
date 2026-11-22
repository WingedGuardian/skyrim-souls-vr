#include "skyui_gate_policy.hpp"
#include <cstdio>
#include <cstdlib>

static int checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main() {
    using namespace skyuiGate;
    // device bounds
    CHECK(trackedDevice(0));
    CHECK(trackedDevice(63));
    CHECK(!trackedDevice(64));
    CHECK(!trackedDevice(0xFFFFFFFFu));
    // copy sizes against a 64-byte slot
    CHECK(copyableSize(64, 64));
    CHECK(copyableSize(4, 64));
    CHECK(!copyableSize(3, 64));
    CHECK(!copyableSize(0, 64));
    CHECK(!copyableSize(65, 64));
    // UI ownership: both locks held by this thread
    CHECK(ownsUi(7, 7, 1, 7, 1));
    CHECK(ownsUi(7, 7, 3, 7, 2));
    CHECK(!ownsUi(7, 8, 1, 7, 1));   // critical section held by another thread
    CHECK(!ownsUi(7, 7, 0, 7, 1));   // critical section not entered
    CHECK(!ownsUi(7, 7, 1, 8, 1));   // UI lock held by another thread
    CHECK(!ownsUi(7, 7, 1, 7, 0));   // UI lock not held
    CHECK(!ownsUi(0, 0, 1, 0, 1));   // no thread id
    std::printf("%d SkyUI gate policy checks passed\n", checks);
    return 0;
}
