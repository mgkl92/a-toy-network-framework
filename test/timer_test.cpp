#include "doctest.h"
#include "TimeWheel.hpp"
#include "EventLoop.hpp"

#include <chrono>
#include <future>
#include <ctime>
#include <thread>
#include <vector>

using namespace mgkl;
using namespace std::chrono_literals;

TEST_CASE("TimeWheel fires in expiration order") {
    TimeWheel wheel;
    std::vector<int> order;

    wheel.schedule(5 * TimeWheel::kTickUs, [&order]() { order.push_back(5); });
    wheel.schedule(1 * TimeWheel::kTickUs, [&order]() { order.push_back(1); });
    wheel.schedule(3 * TimeWheel::kTickUs, [&order]() { order.push_back(3); });

    for (int i = 0; i < 6; ++i)
        wheel.advanceOneTick();

    REQUIRE(order.size() == 3);
    CHECK(order[0] == 1);
    CHECK(order[1] == 3);
    CHECK(order[2] == 5);
    CHECK(wheel.pendingTimers() == 0);
}

TEST_CASE("TimeWheel cancel prevents firing") {
    TimeWheel wheel;
    int hits = 0;

    auto id = wheel.schedule(10 * TimeWheel::kTickUs, [&hits]() { ++hits; });
    wheel.cancel(id);

    for (int i = 0; i < 12; ++i)
        wheel.advanceOneTick();

    CHECK(hits == 0);
    CHECK(wheel.pendingTimers() == 0);
}

TEST_CASE("TimeWheel repeating via nextDelay, self-cancel from callback") {
    TimeWheel wheel;
    int hits = 0;
    TimeWheel::TimerId id = 0;

    id = wheel.schedule(TimeWheel::kTickUs, [&]() {
        ++hits;

        if (hits == 3) {
            wheel.cancel(id);
        }
    }, []() { return TimeWheel::kTickUs; });

    for (int i = 0; i < 20; ++i)
        wheel.advanceOneTick();

    CHECK(hits == 3);
    CHECK(wheel.pendingTimers() == 0);
}

TEST_CASE("TimeWheel cascades through all levels exactly") {
    TimeWheel wheel;
    int fired = 0;

    // L0 (<64), L1 (<4096), L2 (<262144)
    wheel.schedule(30 * TimeWheel::kTickUs, [&fired]() { ++fired; });
    wheel.schedule(2000 * TimeWheel::kTickUs, [&fired]() { ++fired; });
    wheel.schedule(100000 * TimeWheel::kTickUs, [&fired]() { ++fired; });

    auto advanceTo = [&wheel](int64_t target) {
        while (wheel.currentTick() < target)
            wheel.advanceOneTick();
    };

    advanceTo(29);
    CHECK(fired == 0);
    advanceTo(30);
    CHECK(fired == 1);
    advanceTo(1999);
    CHECK(fired == 1);
    advanceTo(2000);
    CHECK(fired == 2);
    advanceTo(99999);
    CHECK(fired == 2);
    advanceTo(100000);
    CHECK(fired == 3);
}

TEST_CASE("TimeWheel boundary ticks fire exactly (multiples of level spans)") {
    TimeWheel wheel;
    int64_t at64 = -1, at4096 = -1, atSpan = -1;

    wheel.schedule(64 * TimeWheel::kTickUs, [&]() { at64 = wheel.currentTick(); });
    wheel.schedule(4096 * TimeWheel::kTickUs, [&]() { at4096 = wheel.currentTick(); });
    wheel.schedule(TimeWheel::kSpanTicks * TimeWheel::kTickUs, [&]() { atSpan = wheel.currentTick(); });

    for (int64_t i = 0; i <= TimeWheel::kSpanTicks; ++i) {
        if (atSpan >= 0)
            break;
        wheel.advanceOneTick();
    }

    CHECK(at64 == 64);
    CHECK(at4096 == 4096);
    CHECK(atSpan == TimeWheel::kSpanTicks);
}

TEST_CASE("TimeWheel repeating with span-multiple interval stays on schedule") {
    TimeWheel wheel;
    std::vector<int64_t> hits;

    wheel.schedule(64 * TimeWheel::kTickUs, [&]() { hits.push_back(wheel.currentTick()); },
                   []() { return 64 * TimeWheel::kTickUs; });

    for (int64_t i = 0; i < 64 * 4; ++i)
        wheel.advanceOneTick();

    REQUIRE(hits.size() == 4);
    CHECK(hits[0] == 64);
    CHECK(hits[1] == 128);
    CHECK(hits[2] == 192);
    CHECK(hits[3] == 256);
}

TEST_CASE("TimeWheel overflow list recovers beyond-span timers") {
    TimeWheel wheel;
    int fired = 0;

    wheel.schedule((TimeWheel::kSpanTicks + 5) * TimeWheel::kTickUs,
                   [&fired]() { ++fired; });

    for (int64_t i = 0; i < TimeWheel::kSpanTicks + 6; ++i)
        wheel.advanceOneTick();

    CHECK(fired == 1);
    CHECK(wheel.pendingTimers() == 0);
}

TEST_CASE("EventLoop runAfter honors wall-clock delay") {
    std::promise<void> ready;
    std::chrono::milliseconds elapsed { 0 };

    std::thread worker([&]() {
        EventLoop loop;
        ready.set_value();

        const auto start = std::chrono::steady_clock::now();
        loop.runAfter(0.2, [&]() {
            elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::steady_clock::now() - start);
            loop.quit();
        });
        loop.runAfter(3.0, [&loop]() { loop.quit(); });  // 兜底
        loop.loop();
    });

    ready.get_future().wait();
    worker.join();

    // timerfd 纳秒换算回归：修复前 0.2s 会以 0.2ms 触发
    CHECK(elapsed.count() >= 150);
    CHECK(elapsed.count() < 3000);
}

TEST_CASE("EventLoop timer facade integration") {
    std::promise<void> ready;
    int everyHits = 0;

    std::thread worker([&]() {
        EventLoop loop;
        ready.set_value();

        loop.runAfter(0.2, []() {});

        TimeWheel::TimerId id = 0;
        id = loop.runEvery(0.1, [&loop, &everyHits, &id]() {
            ++everyHits;

            if (everyHits == 3) {
                loop.cancel(id);
            }
        });

        loop.runAfter(1.0, [&loop]() { loop.quit(); });
        loop.loop();
    });

    ready.get_future().wait();
    worker.join();

    CHECK(everyHits == 3);
}

namespace {

time_t localTime(int y, int mo, int d, int h, int mi, int s) {
    struct tm t {};
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    t.tm_sec = s;
    t.tm_isdst = -1;
    return ::mktime(&t);
}

struct tm localOf(time_t when) {
    struct tm t;
    ::localtime_r(&when, &t);
    return t;
}

}  // namespace

TEST_CASE("Wall clock daily delay") {
    // 2026-12-12 10:00 本地时间
    time_t now = localTime(2026, 12, 12, 10, 0, 0);

    int64_t later = detail::nextDailyDelayUs(12, 0, 0, now);
    CHECK(later / 1000000 == 2 * 3600 + 1);  // +1s slack

    int64_t tomorrow = detail::nextDailyDelayUs(9, 0, 0, now);
    CHECK(tomorrow / 1000000 == 23 * 3600 + 1);
}

TEST_CASE("Wall clock weekly lands on masked weekday") {
    time_t now = localTime(2026, 12, 12, 10, 0, 0);
    int today = localOf(now).tm_wday;

    // 今天稍后 + 下周同一天都合法：验证落点星期几与时刻
    int64_t d = detail::nextWeeklyDelayUs(1 << today, 3, 0, 0, now);
    REQUIRE(d > 0);

    struct tm landed = localOf(now + d / 1000000);
    CHECK(landed.tm_wday == today);
    CHECK(landed.tm_hour == 3);
}

TEST_CASE("Wall clock monthly day 31 skips short months") {
    time_t now = localTime(2026, 1, 31, 23, 0, 0);

    int64_t d = detail::nextMonthlyDelayUs(31, 0, 0, 0, now);
    REQUIRE(d > 0);

    struct tm landed = localOf(now + d / 1000000);
    CHECK(landed.tm_mday == 31);
    CHECK(landed.tm_mon >= 1);  // 2 月被跳过（>=March，0 基）
}

TEST_CASE("Wall clock monthly day 0 hits last day") {
    time_t now = localTime(2026, 1, 20, 12, 0, 0);

    int64_t d = detail::nextMonthlyDelayUs(0, 0, 0, 0, now);
    REQUIRE(d > 0);

    time_t when = now + d / 1000000;
    struct tm nextDay = localOf(when + 24 * 3600);
    CHECK(nextDay.tm_mday == 1);  // 命中日+1 是月初
}

TEST_CASE("Wall clock yearly Feb 29 waits for leap year") {
    time_t now = localTime(2026, 6, 1, 0, 0, 0);

    int64_t d = detail::nextYearlyDelayUs(2, 29, 12, 0, 0, now);
    REQUIRE(d > 0);

    struct tm landed = localOf(now + d / 1000000);
    CHECK(landed.tm_year + 1900 == 2028);
    CHECK(landed.tm_mon == 1);
    CHECK(landed.tm_mday == 29);
}
