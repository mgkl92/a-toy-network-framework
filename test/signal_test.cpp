#include "doctest.h"
#include "EventLoop.hpp"
#include "SignalSource.hpp"

#include <sys/signal.h>
#include <map>

using namespace mgkl;

TEST_CASE("SignalSource delivers signals through the event loop") {
    EventLoop loop;
    std::map<int, int> hits;
    SignalSource src(&loop, { SIGUSR1, SIGUSR2 }, [&hits, &loop](int sig) {
        ++hits[sig];

        if (hits[SIGUSR1] && hits[SIGUSR2]) {
            loop.quit();
        }
    });

    loop.runAfter(0.1, []() { ::raise(SIGUSR1); });
    loop.runAfter(0.2, []() { ::raise(SIGUSR2); });
    loop.runAfter(3.0, [&loop]() { loop.quit(); });  // 兜底

    loop.loop();

    CHECK(hits[SIGUSR1] == 1);
    CHECK(hits[SIGUSR2] == 1);
}
