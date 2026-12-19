#ifndef MGKL_REACTOR_WALL_CLOCK_H_
#define MGKL_REACTOR_WALL_CLOCK_H_

#include <cstdint>
#include <ctime>
#include <memory>

#include "mgkl/base/non_copyable.h"

namespace mgkl {

namespace detail {

// 墙钟调度延迟计算（系统本地时区，mktime 处理 DST 缺口；
// 返回严格大于 0 的微秒数。nowSecs 为 time(2) 秒值）
// dayMask: bit0=周日 ... bit6=周六；day=0 表示月末最后一天
int64_t NextDailyDelayUs(int hour, int min, int sec, time_t now_secs);
int64_t NextWeeklyDelayUs(int day_mask, int hour, int min, int sec,
                          time_t now_secs);
int64_t NextMonthlyDelayUs(int day, int hour, int min, int sec,
                           time_t now_secs);
int64_t NextYearlyDelayUs(int month, int day, int hour, int min, int sec,
                          time_t now_secs);

}  // namespace detail

// 墙钟/本地时区抽象：EventLoop 的墙钟调度通过它计算下一次触发延迟，
// 测试可注入假时钟；生产默认 SystemWallClock。
class WallClock : NonCopyable {
 public:
  virtual ~WallClock() = default;

  virtual time_t NowSeconds() const = 0;

  virtual int64_t NextDailyDelayUs(int hour, int min, int sec) const = 0;

  virtual int64_t NextWeeklyDelayUs(int day_mask, int hour, int min,
                                    int sec) const = 0;

  virtual int64_t NextMonthlyDelayUs(int day, int hour, int min,
                                     int sec) const = 0;

  virtual int64_t NextYearlyDelayUs(int month, int day, int hour, int min,
                                    int sec) const = 0;
};

class SystemWallClock : public WallClock {
 public:
  time_t NowSeconds() const override;

  int64_t NextDailyDelayUs(int hour, int min, int sec) const override;

  int64_t NextWeeklyDelayUs(int day_mask, int hour, int min,
                            int sec) const override;

  int64_t NextMonthlyDelayUs(int day, int hour, int min,
                             int sec) const override;

  int64_t NextYearlyDelayUs(int month, int day, int hour, int min,
                            int sec) const override;
};

std::shared_ptr<WallClock> MakeSystemWallClock();

}  // namespace mgkl

#endif  // MGKL_REACTOR_WALL_CLOCK_H_
