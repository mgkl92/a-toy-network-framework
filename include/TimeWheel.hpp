#pragma once

#include "NonCopyable.hpp"

#include <cstdint>
#include <ctime>
#include <functional>
#include <list>
#include <memory>
#include <unordered_map>
#include <vector>

namespace mgkl {

// 层级时间轮（3 级 x 64 槽，tick = 100ms，跨度 64^3 tick ≈ 7.28 小时）
// - 跨度外的定时器进入溢出链表，每个完整周期回收一次
// - 支持动态周期的重复任务（墙钟调度依赖此特性处理夏令时漂移）
// - 非线程安全：必须由所属 EventLoop 线程驱动（EventLoop 门面负责该不变式）
class TimeWheel: NonCopyable {
public:
    static constexpr int64_t kTickUs = 100 * 1000;
    static constexpr int64_t kSpanTicks = 64LL * 64 * 64;  // 跨度 ≈ 7.28 小时
    using TimerId = uint64_t;
    using Callback = std::function<void()>;

    // 返回下一次触发的延迟（微秒）；为空表示一次性任务
    using NextDelay = std::function<int64_t()>;

    static constexpr TimerId kInvalidTimerId = 0;

    // delayUs <= 0 时在下个 tick 触发
    TimerId schedule(int64_t delayUs, Callback cb, NextDelay nextDelay = NextDelay());

    // 取消：对未触发/重复中的任务均生效；回调执行中取消自身是安全的（惰性删除）
    void cancel(TimerId id);

    // 由 EventLoop 的 timerfd 驱动；调用方需按读到的 tick 数推进
    void advanceOneTick();

    int64_t currentTick() const {
        return currentTick_;
    }

    // 含已 cancel 但尚未惰性回收的 entry（取消条目在到达其槽位或
    // 溢出回收时清理）
    size_t pendingTimers() const {
        return entries_.size();
    }

private:
    static constexpr int kLevels = 3;
    static constexpr int kSlots = 64;

    struct Entry {
        TimerId id;
        int64_t expireTick;
        Callback cb;
        NextDelay nextDelay;
        bool cancelled = false;
    };

    // 插入既有 entry（重排/回收时使用）
    void insertEntry(Entry * entry);
    // 计算 expireTick 应放置的层与槽
    void placeInto(Entry * entry, int & level, int & slot);
    // 到期处理：触发/取消/按 nextDelay 重排
    void handleExpired(Entry * entry);

    int64_t currentTick_ = 0;
    TimerId nextId_ = 1;
    std::list<Entry *> buckets_[kLevels][kSlots];
    std::vector<Entry *> overflow_;
    std::unordered_map<TimerId, std::unique_ptr<Entry>> entries_;
};

namespace detail {

// 墙钟调度延迟计算（系统本地时区，mktime 处理 DST 缺口；
// 返回严格大于 0 的微秒数。nowSecs 为 time(2) 秒值）
// dayMask: bit0=周日 ... bit6=周六；day=0 表示月末最后一天
int64_t nextDailyDelayUs(int hour, int min, int sec, time_t nowSecs);
int64_t nextWeeklyDelayUs(int dayMask, int hour, int min, int sec, time_t nowSecs);
int64_t nextMonthlyDelayUs(int day, int hour, int min, int sec, time_t nowSecs);
int64_t nextYearlyDelayUs(int month, int day, int hour, int min, int sec, time_t nowSecs);

}  // namespace detail

}  // namespace mgkl
