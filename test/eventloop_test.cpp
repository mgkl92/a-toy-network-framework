#include "doctest.h"
#include "EventLoop.hpp"
#include "EventLoopThread.hpp"

#include <atomic>
#include <future>
#include <thread>

using namespace mgkl;

TEST_CASE("runInLoop executes immediately on loop thread") {
    EventLoop loop;
    int hits = 0;

    loop.runInLoop([&hits]() { ++hits; });

    CHECK(hits == 1);
}

TEST_CASE("quit before loop makes loop return immediately") {
    EventLoop loop;

    loop.quit();
    loop.loop();

    CHECK_FALSE(loop.isLooping());
}

TEST_CASE("pending functors drained after quit") {
    EventLoop loop;
    std::atomic_int hits{ 0 };

    loop.queueInLoop([&hits]() { ++hits; });
    loop.quit();
    loop.loop();

    CHECK(hits == 1);
}

TEST_CASE("cross-thread queueInLoop wakes the running loop") {
    std::promise<EventLoop *> ready;
    std::atomic_int hits{ 0 };

    std::thread worker([&ready, &hits]() {
        EventLoop loop;
        ready.set_value(&loop);
        loop.loop();
        CHECK(hits == 1);
    });

    EventLoop * loop = ready.get_future().get();
    std::promise<void> ran;
    loop->queueInLoop([&hits, &ran]() {
        ++hits;
        ran.set_value();
    });
    ran.get_future().wait();

    loop->quit();
    worker.join();

    CHECK(hits == 1);
}

TEST_CASE("EventLoopThread startLoop and destruction") {
    EventLoopThread elt;
    EventLoop * loop = elt.startLoop();
    REQUIRE(loop != nullptr);

    std::promise<int> done;
    loop->runInLoop([&done]() { done.set_value(42); });

    CHECK(done.get_future().get() == 42);
    // ~EventLoopThread 会 quit 并 join
}
