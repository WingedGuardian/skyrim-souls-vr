#include "skyui_gate_policy.hpp"
#include <cstdio>
#include <cstdlib>

static int checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main() {
    using namespace skyuiGate;
    // ordering with wrap
    CHECK(notOlder(5, 5));
    CHECK(notOlder(5, 6));
    CHECK(!notOlder(6, 5));
    CHECK(notOlder(0xFFFFFFFFu, 0));      // wrap forward
    CHECK(!notOlder(0, 0xFFFFFFFFu));     // wrap backward

    Delivered d{};
    // first packet of either kind is delivered
    CHECK(deliverDirect(d, 10));
    CHECK(deliverDeferred(d, 10));
    markDelivered(d, 10);
    // main thread: repeats and newer pass, older is refused
    CHECK(deliverDirect(d, 10));
    CHECK(deliverDirect(d, 11));
    CHECK(!deliverDirect(d, 9));
    // deferred: only strictly newer
    CHECK(!deliverDeferred(d, 10));
    CHECK(!deliverDeferred(d, 9));
    CHECK(deliverDeferred(d, 11));
    // a deferred copy that the main thread overtook is dropped
    markDelivered(d, 12);
    CHECK(!deliverDeferred(d, 11));
    CHECK(deliverDeferred(d, 13));
    // wrap across delivery
    markDelivered(d, 0xFFFFFFFEu);
    CHECK(deliverDeferred(d, 0xFFFFFFFFu));
    CHECK(deliverDeferred(d, 1));
    CHECK(!deliverDirect(d, 0xFFFFFFF0u));
    // device bounds
    CHECK(trackedDevice(0));
    CHECK(trackedDevice(63));
    CHECK(!trackedDevice(64));
    CHECK(!trackedDevice(0xFFFFFFFFu));
    std::printf("%d SkyUI gate policy checks passed\n", checks);
    return 0;
}
