#include "mgkl/reactor/wall_clock.h"

#include <ctime>
#include <functional>

namespace mgkl {
namespace detail {

namespace {

int64_t SecondsToUs(time_t when, time_t now_secs) {
  return static_cast<int64_t>(when - now_secs + 1) * 1000000;
}

// 以 now 所在日为第 0 天逐日向后扫描：
// 每天构造 hour:min:sec 的候选点，mktime 归一化后由 match 判定是否目标日
// （月末/二月等非法日会在归一化后错位，match 据此跳过）
int64_t ScanDays(int max_days, const struct tm& base, int hour, int min,
                 int sec, time_t now_secs,
                 const std::function<bool(const struct tm&)>& match) {
  struct tm t = base;
  t.tm_hour = hour;
  t.tm_min = min;
  t.tm_sec = sec;

  for (int i = 0; i < max_days; ++i) {
    struct tm probe = t;
    probe.tm_mday += i;
    probe.tm_isdst = -1;
    time_t when = ::mktime(&probe);

    if (when == static_cast<time_t>(-1)) {
      continue;
    }

    if (when > now_secs && match(probe)) {
      return SecondsToUs(when, now_secs);
    }
  }

  return 0;
}

bool IsLastDayOfMonth(const struct tm& normalized) {
  struct tm nx = normalized;
  nx.tm_mday += 1;
  nx.tm_isdst = -1;

  if (::mktime(&nx) == static_cast<time_t>(-1)) {
    return false;
  }

  return nx.tm_mday == 1;
}

}  // namespace

int64_t NextDailyDelayUs(int hour, int min, int sec, time_t now_secs) {
  struct tm base;
  ::localtime_r(&now_secs, &base);

  return ScanDays(2, base, hour, min, sec, now_secs,
                  [](const struct tm&) { return true; });
}

int64_t NextWeeklyDelayUs(int day_mask, int hour, int min, int sec,
                          time_t now_secs) {
  struct tm base;
  ::localtime_r(&now_secs, &base);

  const int mask = (day_mask == 0) ? 0x7F : day_mask;

  return ScanDays(
      8, base, hour, min, sec, now_secs,
      [mask](const struct tm& t) { return (mask & (1 << t.tm_wday)) != 0; });
}

int64_t NextMonthlyDelayUs(int day, int hour, int min, int sec,
                           time_t now_secs) {
  struct tm base;
  ::localtime_r(&now_secs, &base);

  const int want = day;

  return ScanDays(62, base, hour, min, sec, now_secs,
                  [want](const struct tm& t) {
                    if (want == 0) {
                      return IsLastDayOfMonth(t);
                    }

                    return t.tm_mday == want;
                  });
}

int64_t NextYearlyDelayUs(int month, int day, int hour, int min, int sec,
                          time_t now_secs) {
  struct tm base;
  ::localtime_r(&now_secs, &base);

  const int want_month = month - 1;  // tm_mon 是 0 基
  const int want_day = day;

  // 闰日间隔最长 8 年（如 2096→2104），逐年试到命中
  for (int year = base.tm_year; year <= base.tm_year + 8; ++year) {
    struct tm t = base;
    t.tm_year = year;
    t.tm_mon = want_month;
    t.tm_mday = want_day;
    t.tm_hour = hour;
    t.tm_min = min;
    t.tm_sec = sec;
    t.tm_isdst = -1;
    time_t when = ::mktime(&t);

    if (when == static_cast<time_t>(-1) || when <= now_secs) {
      continue;
    }

    // 归一化后仍是目标月/日才有效（例如 2 月 31 日自动顺延到明年）
    if (t.tm_mon == want_month && t.tm_mday == want_day) {
      return SecondsToUs(when, now_secs);
    }
  }

  return 0;
}

}  // namespace detail

time_t SystemWallClock::NowSeconds() const { return ::time(nullptr); }

int64_t SystemWallClock::NextDailyDelayUs(int hour, int min, int sec) const {
  return detail::NextDailyDelayUs(hour, min, sec, NowSeconds());
}

int64_t SystemWallClock::NextWeeklyDelayUs(int day_mask, int hour, int min,
                                           int sec) const {
  return detail::NextWeeklyDelayUs(day_mask, hour, min, sec, NowSeconds());
}

int64_t SystemWallClock::NextMonthlyDelayUs(int day, int hour, int min,
                                            int sec) const {
  return detail::NextMonthlyDelayUs(day, hour, min, sec, NowSeconds());
}

int64_t SystemWallClock::NextYearlyDelayUs(int month, int day, int hour,
                                           int min, int sec) const {
  return detail::NextYearlyDelayUs(month, day, hour, min, sec, NowSeconds());
}

std::shared_ptr<WallClock> MakeSystemWallClock() {
  return std::make_shared<SystemWallClock>();
}

}  // namespace mgkl
