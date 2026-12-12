#include "TimeWheel.hpp"

#include <ctime>
#include <functional>

namespace mgkl {
namespace detail {

namespace {

int64_t secondsToUs(time_t when, time_t nowSecs) {
    return static_cast<int64_t>(when - nowSecs + 1) * 1000000;
}

// 以 now 所在日为第 0 天逐日向后扫描：
// 每天构造 hour:min:sec 的候选点，mktime 归一化后由 match 判定是否目标日
// （月末/二月等非法日会在归一化后错位，match 据此跳过）
int64_t scanDays(int maxDays, const struct tm & base, int hour, int min, int sec,
                 time_t nowSecs, const std::function<bool(const struct tm &)> & match) {
    struct tm t = base;
    t.tm_hour = hour;
    t.tm_min = min;
    t.tm_sec = sec;

    for (int i = 0; i < maxDays; ++i) {
        struct tm probe = t;
        probe.tm_mday += i;
        probe.tm_isdst = -1;
        time_t when = ::mktime(&probe);

        if (when == static_cast<time_t>(-1)) {
            continue;
        }

        if (when > nowSecs && match(probe)) {
            return secondsToUs(when, nowSecs);
        }
    }

    return 0;
}

bool isLastDayOfMonth(const struct tm & normalized) {
    struct tm nx = normalized;
    nx.tm_mday += 1;
    nx.tm_isdst = -1;

    if (::mktime(&nx) == static_cast<time_t>(-1)) {
        return false;
    }

    return nx.tm_mday == 1;
}

}  // namespace

int64_t nextDailyDelayUs(int hour, int min, int sec, time_t nowSecs) {
    struct tm base;
    ::localtime_r(&nowSecs, &base);

    return scanDays(2, base, hour, min, sec, nowSecs, [](const struct tm &) { return true; });
}

int64_t nextWeeklyDelayUs(int dayMask, int hour, int min, int sec, time_t nowSecs) {
    struct tm base;
    ::localtime_r(&nowSecs, &base);

    const int mask = (dayMask == 0) ? 0x7F : dayMask;

    return scanDays(8, base, hour, min, sec, nowSecs,
                    [mask](const struct tm & t) { return (mask & (1 << t.tm_wday)) != 0; });
}

int64_t nextMonthlyDelayUs(int day, int hour, int min, int sec, time_t nowSecs) {
    struct tm base;
    ::localtime_r(&nowSecs, &base);

    const int want = day;

    return scanDays(62, base, hour, min, sec, nowSecs,
                    [want](const struct tm & t) {
                        if (want == 0) {
                            return isLastDayOfMonth(t);
                        }

                        return t.tm_mday == want;
                    });
}

int64_t nextYearlyDelayUs(int month, int day, int hour, int min, int sec, time_t nowSecs) {
    struct tm base;
    ::localtime_r(&nowSecs, &base);

    const int wantMonth = month - 1;  // tm_mon 是 0 基
    const int wantDay = day;

    // 闰日间隔最长 8 年（如 2096→2104），逐年试到命中
    for (int year = base.tm_year; year <= base.tm_year + 8; ++year) {
        struct tm t = base;
        t.tm_year = year;
        t.tm_mon = wantMonth;
        t.tm_mday = wantDay;
        t.tm_hour = hour;
        t.tm_min = min;
        t.tm_sec = sec;
        t.tm_isdst = -1;
        time_t when = ::mktime(&t);

        if (when == static_cast<time_t>(-1) || when <= nowSecs) {
            continue;
        }

        // 归一化后仍是目标月/日才有效（例如 2 月 31 日自动顺延到明年）
        if (t.tm_mon == wantMonth && t.tm_mday == wantDay) {
            return secondsToUs(when, nowSecs);
        }
    }

    return 0;
}

}  // namespace detail
}  // namespace mgkl
