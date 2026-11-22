#include "skyui_gate_policy.hpp"
#include <cstdio>
#include <cstdlib>

static int checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main() {
    using namespace skyuiGate;
    // a copy is delivered only while no main-thread delivery happened after it
    CHECK(deliverDeferred(0, 0));
    CHECK(deliverDeferred(7, 7));
    CHECK(!deliverDeferred(7, 8));
    CHECK(!deliverDeferred(8, 7));
    CHECK(deliverDeferred(0xFFFFFFFFu, 0xFFFFFFFFu));
    CHECK(!deliverDeferred(0xFFFFFFFFu, 0));  // epoch wrapped past the copy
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
    std::printf("%d SkyUI gate policy checks passed\n", checks);
    return 0;
}
