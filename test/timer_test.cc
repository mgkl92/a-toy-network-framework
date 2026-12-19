#include <chrono>
#include <ctime>
#include <future>
#include <thread>
#include <vector>

#include "doctest.h"

#include "mgkl/reactor/event_loop.h"
#include "mgkl/reactor/time_wheel.h"

namespace mgkl {

TEST_CASE("TimeWheel fires in expiration order") {
  TimeWheel wheel;
  std::vector<int> order;

  wheel.Schedule(5 * TimeWheel::kTickUs, [&order]() { order.push_back(5); });
  wheel.Schedule(1 * TimeWheel::kTickUs, [&order]() { order.push_back(1); });
  wheel.Schedule(3 * TimeWheel::kTickUs, [&order]() { order.push_back(3); });

  for (int i = 0; i < 6; ++i) wheel.AdvanceOneTick();

  REQUIRE(order.size() == 3);
  CHECK(order[0] == 1);
  CHECK(order[1] == 3);
  CHECK(order[2] == 5);
  CHECK(wheel.PendingTimers() == 0);
}

TEST_CASE("TimeWheel rounds positive delays up to the next tick") {
  TimeWheel wheel;
  int hits = 0;

  wheel.Schedule(150000, [&hits]() { ++hits; });
  wheel.AdvanceOneTick();
  CHECK(hits == 0);
  wheel.AdvanceOneTick();
  CHECK(hits == 1);
}

TEST_CASE("TimeWheel cancel prevents firing") {
  TimeWheel wheel;
  int hits = 0;

  auto id = wheel.Schedule(10 * TimeWheel::kTickUs, [&hits]() { ++hits; });
  wheel.Cancel(id);

  for (int i = 0; i < 12; ++i) wheel.AdvanceOneTick();

  CHECK(hits == 0);
  CHECK(wheel.PendingTimers() == 0);
}

TEST_CASE("TimeWheel repeating via nextDelay, self-cancel from callback") {
  TimeWheel wheel;
  int hits = 0;
  TimeWheel::TimerId id = 0;

  id = wheel.Schedule(
      TimeWheel::kTickUs,
      [&]() {
        ++hits;

        if (hits == 3) {
          wheel.Cancel(id);
        }
      },
      []() { return TimeWheel::kTickUs; });

  for (int i = 0; i < 20; ++i) wheel.AdvanceOneTick();

  CHECK(hits == 3);
  CHECK(wheel.PendingTimers() == 0);
}

TEST_CASE("TimeWheel cascades through all levels exactly") {
  TimeWheel wheel;
  int fired = 0;

  // L0 (<64), L1 (<4096), L2 (<262144)
  wheel.Schedule(30 * TimeWheel::kTickUs, [&fired]() { ++fired; });
  wheel.Schedule(2000 * TimeWheel::kTickUs, [&fired]() { ++fired; });
  wheel.Schedule(100000 * TimeWheel::kTickUs, [&fired]() { ++fired; });

  auto advance_to = [&wheel](int64_t target) {
    while (wheel.CurrentTick() < target) wheel.AdvanceOneTick();
  };

  advance_to(29);
  CHECK(fired == 0);
  advance_to(30);
  CHECK(fired == 1);
  advance_to(1999);
  CHECK(fired == 1);
  advance_to(2000);
  CHECK(fired == 2);
  advance_to(99999);
  CHECK(fired == 2);
  advance_to(100000);
  CHECK(fired == 3);
}

TEST_CASE("TimeWheel boundary ticks fire exactly (multiples of level spans)") {
  TimeWheel wheel;
  int64_t at64 = -1, at4096 = -1, at_span = -1;

  wheel.Schedule(64 * TimeWheel::kTickUs,
                 [&]() { at64 = wheel.CurrentTick(); });
  wheel.Schedule(4096 * TimeWheel::kTickUs,
                 [&]() { at4096 = wheel.CurrentTick(); });
  wheel.Schedule(TimeWheel::kSpanTicks * TimeWheel::kTickUs,
                 [&]() { at_span = wheel.CurrentTick(); });

  for (int64_t i = 0; i <= TimeWheel::kSpanTicks; ++i) {
    if (at_span >= 0) break;
    wheel.AdvanceOneTick();
  }

  CHECK(at64 == 64);
  CHECK(at4096 == 4096);
  CHECK(at_span == TimeWheel::kSpanTicks);
}

TEST_CASE("TimeWheel repeating with span-multiple interval stays on schedule") {
  TimeWheel wheel;
  std::vector<int64_t> hits;

  wheel.Schedule(
      64 * TimeWheel::kTickUs, [&]() { hits.push_back(wheel.CurrentTick()); },
      []() { return 64 * TimeWheel::kTickUs; });

  for (int64_t i = 0; i < 64 * 4; ++i) wheel.AdvanceOneTick();

  REQUIRE(hits.size() == 4);
  CHECK(hits[0] == 64);
  CHECK(hits[1] == 128);
  CHECK(hits[2] == 192);
  CHECK(hits[3] == 256);
}

TEST_CASE("TimeWheel overflow list recovers beyond-span timers") {
  TimeWheel wheel;
  int fired = 0;

  wheel.Schedule((TimeWheel::kSpanTicks + 5) * TimeWheel::kTickUs,
                 [&fired]() { ++fired; });

  for (int64_t i = 0; i < TimeWheel::kSpanTicks + 6; ++i)
    wheel.AdvanceOneTick();

  CHECK(fired == 1);
  CHECK(wheel.PendingTimers() == 0);
}

TEST_CASE("EventLoop runAfter honors wall-clock delay") {
  std::promise<void> ready;
  std::chrono::milliseconds elapsed{0};

  std::thread worker([&]() {
    EventLoop loop;
    ready.set_value();

    const auto start = std::chrono::steady_clock::now();
    loop.RunAfter(0.2, [&]() {
      elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
          std::chrono::steady_clock::now() - start);
      loop.Quit();
    });
    loop.RunAfter(3.0, [&loop]() { loop.Quit(); });  // 兜底
    loop.Loop();
  });

  ready.get_future().wait();
  worker.join();

  // timerfd 纳秒换算回归：修复前 0.2s 会以 0.2ms 触发
  CHECK(elapsed.count() >= 150);
  CHECK(elapsed.count() < 3000);
}

TEST_CASE("EventLoop timer facade integration") {
  std::promise<void> ready;
  int every_hits = 0;

  std::thread worker([&]() {
    EventLoop loop;
    ready.set_value();

    loop.RunAfter(0.2, []() {});

    TimeWheel::TimerId id = 0;
    id = loop.RunEvery(0.1, [&loop, &every_hits, &id]() {
      ++every_hits;

      if (every_hits == 3) {
        loop.Cancel(id);
      }
    });

    loop.RunAfter(1.0, [&loop]() { loop.Quit(); });
    loop.Loop();
  });

  ready.get_future().wait();
  worker.join();

  CHECK(every_hits == 3);
}

namespace {

time_t LocalTime(int y, int mo, int d, int h, int mi, int s) {
  struct tm t{};
  t.tm_year = y - 1900;
  t.tm_mon = mo - 1;
  t.tm_mday = d;
  t.tm_hour = h;
  t.tm_min = mi;
  t.tm_sec = s;
  t.tm_isdst = -1;
  return ::mktime(&t);
}

struct tm LocalOf(time_t when) {
  struct tm t;
  ::localtime_r(&when, &t);
  return t;
}

}  // namespace

TEST_CASE("Wall clock daily delay") {
  // 2026-12-12 10:00 本地时间
  time_t now = LocalTime(2026, 12, 12, 10, 0, 0);

  int64_t later = detail::NextDailyDelayUs(12, 0, 0, now);
  CHECK(later / 1000000 == 2 * 3600 + 1);  // +1s slack

  int64_t tomorrow = detail::NextDailyDelayUs(9, 0, 0, now);
  CHECK(tomorrow / 1000000 == 23 * 3600 + 1);
}

TEST_CASE("Wall clock weekly lands on masked weekday") {
  time_t now = LocalTime(2026, 12, 12, 10, 0, 0);
  int today = LocalOf(now).tm_wday;

  // 今天稍后 + 下周同一天都合法：验证落点星期几与时刻
  int64_t d = detail::NextWeeklyDelayUs(1 << today, 3, 0, 0, now);
  REQUIRE(d > 0);

  struct tm landed = LocalOf(now + d / 1000000);
  CHECK(landed.tm_wday == today);
  CHECK(landed.tm_hour == 3);
}

TEST_CASE("Wall clock monthly day 31 skips short months") {
  time_t now = LocalTime(2026, 1, 31, 23, 0, 0);

  int64_t d = detail::NextMonthlyDelayUs(31, 0, 0, 0, now);
  REQUIRE(d > 0);

  struct tm landed = LocalOf(now + d / 1000000);
  CHECK(landed.tm_mday == 31);
  CHECK(landed.tm_mon >= 1);  // 2 月被跳过（>=March，0 基）
}

TEST_CASE("Wall clock monthly day 0 hits last day") {
  time_t now = LocalTime(2026, 1, 20, 12, 0, 0);

  int64_t d = detail::NextMonthlyDelayUs(0, 0, 0, 0, now);
  REQUIRE(d > 0);

  time_t when = now + d / 1000000;
  struct tm next_day = LocalOf(when + 24 * 3600);
  CHECK(next_day.tm_mday == 1);  // 命中日+1 是月初
}

TEST_CASE("Wall clock yearly Feb 29 waits for leap year") {
  time_t now = LocalTime(2026, 6, 1, 0, 0, 0);

  int64_t d = detail::NextYearlyDelayUs(2, 29, 12, 0, 0, now);
  REQUIRE(d > 0);

  struct tm landed = LocalOf(now + d / 1000000);
  CHECK(landed.tm_year + 1900 == 2028);
  CHECK(landed.tm_mon == 1);
  CHECK(landed.tm_mday == 29);
}

namespace {

class FakeWallClock : public WallClock {
 public:
  time_t NowSeconds() const override { return 1000; }

  int64_t NextDailyDelayUs(int, int, int) const override {
    return TimeWheel::kTickUs;
  }

  int64_t NextWeeklyDelayUs(int, int, int, int) const override {
    return TimeWheel::kTickUs;
  }

  int64_t NextMonthlyDelayUs(int, int, int, int) const override {
    return TimeWheel::kTickUs;
  }

  int64_t NextYearlyDelayUs(int, int, int, int, int) const override {
    return TimeWheel::kTickUs;
  }
};

}  // namespace

TEST_CASE("EventLoop uses injected WallClock for wall schedules") {
  auto clock = std::make_shared<FakeWallClock>();
  EventLoop loop(
      [](EventLoop* owner) { return Poller::NewDefaultPoller(owner); }, clock);
  int hits = 0;

  loop.RunDailyAt(0, 0, 0, [&]() {
    ++hits;
    loop.Quit();
  });
  loop.RunAfter(2.0, [&loop]() { loop.Quit(); });
  loop.Loop();

  CHECK(hits == 1);
}

}  // namespace mgkl
