#pragma once

#include "NonCopyable.hpp"
#include "Timestamp.hpp"
#include "CurrentThread.hpp"
#include "TimeWheel.hpp"

#include <functional>
#include <vector>
#include <atomic>
#include <memory>
#include <mutex>

namespace mgkl {

class Channel;
class Poller;

// 事件循环类 (Reactor)
// One Poller Per Thread
// 使用主从 Reactor 模型时，要保证 Main Reactor 与 Sub Reactor 之间的通信
class EventLoop: NonCopyable {
public:
    using Functor = std::function<void()>;

    EventLoop();

    ~EventLoop();

    // 开始事件循环
    void loop();

    // 退出事件循环
    void quit();

    Timestamp pollReturnTime() const {
        return pollReturnTime_;
    }

    // 在当前 EventLoop 中执行回调函数
    void runInLoop(Functor cb);

    // 将回调函数放入到队列，唤醒 EventLoop 所在线程并执行回调函数
    void queueInLoop(Functor cb);

    // 通过 eventfd 唤醒 EventLoop 所在线程
    void wakeup();

    // 交由 EPollPoler 更新相应 Channel 的状态
    void updateChannel(Channel * channel);

    void removeChannel(Channel * channel);

    bool hasChannel(Channel * channel);

    // 判断 EventLoop 对象是否在自己线程内
    bool isInLoopThread() const {
        return threadId_ == CurrentThread::tid();
    }

    // 供脱离 loop 生命周期不可控的线程（如 DNS 解析线程）在 queueInLoop 前检查；
    // 旗标由 shared_ptr 保活，读它永远安全，但不消除"检查后销毁"的固有竞态窗口，
    // 使用方必须同时保证对象图（Connector 等）先于 loop 停止被停止
    const std::shared_ptr<std::atomic_bool> & aliveFlag() const {
        return aliveFlag_;
    }

    // 断言调用发生在 loop 所在线程（跨线程状态篡改的第一道防线）
    // 约定：线程亲和性违规用本函数（LOG_FATAL，release 下仍生效）；
    // 程序性状态不变式用 assert()（仅 debug）。两套机制各有分工，见 README
    void assertInLoopThread();

    // ---- 定时器门面（均要求 loop 线程调用，语义与 muduo 对齐）----
    using TimerId = TimeWheel::TimerId;
    static constexpr TimerId kInvalidTimer = TimeWheel::kInvalidTimerId;

    TimerId runAfter(double delaySeconds, Functor cb);

    // intervalSeconds 周期重复；回调内 cancelTimer(id) 可终止后续
    TimerId runEvery(double intervalSeconds, Functor cb);

    TimerId runAt(Timestamp when, Functor cb);

    void cancelTimer(TimerId id);

    // ---- 墙钟调度（系统本地时区，逐次用 mktime 重算下一次发生点）
    // DST 前进日（本地钟跳过 02:00-03:00 这类区间）：mktime 归一化把不可存在的
    // 发生点顺延到跳变之后当日触发一次；回退日（同一墙钟时间出现两次）：
    // 只在先发生的时刻触发一次，不重复执行 ----
    // dayMask: bit0=周日...bit6=周六，0 视为每天；day=0 表示月末
    TimerId runDailyAt(int hour, int min, int sec, Functor cb);
    TimerId runWeeklyAt(int dayMask, int hour, int min, int sec, Functor cb);
    TimerId runMonthlyAt(int day, int hour, int min, int sec, Functor cb);
    TimerId runYearlyAt(int month, int day, int hour, int min, int sec, Functor cb);

private:
    void handleRead();

    // timerfd tick 驱动时间轮
    void onTimerTick();

    // 执行上层回调函数
    void doPendingFunctors();

    using ChannelList = std::vector<Channel *>;

    std::atomic_bool looping_;

    std::atomic_bool quit_;

    // 标识 EventLoop 所属线程
    const pid_t threadId_;

    // 返回事件发生时间戳
    Timestamp pollReturnTime_;
    std::unique_ptr<Poller> poller_;

    //  当 Main Ractor 获取新的 Channel 时，以轮询方式选择一个 Sub Reactor 并 wakeupFd_ 将其唤醒来处理 Channel
    int wakeupFd_;
    std::unique_ptr<Channel> wakeupChannel_;

    ChannelList activeChannels_;

    // 标识当前 EventLoop 是否有需要执行的回调函数
    std::atomic_bool callingPendingFunctors_;

    // 存储 EventLoop 需要执行的回调函数
    std::vector<Functor> pendingFunctors_;

    // 保护对 pendingFunctor_ 的访问
    std::mutex mutex_;

    std::shared_ptr<std::atomic_bool> aliveFlag_ { std::make_shared<std::atomic_bool>(true) };

    // 层级时间轮 + 周期 timerfd 驱动
    TimeWheel timeWheel_;
    int timerfd_;
    std::unique_ptr<Channel> timerChannel_;
};

}  // namespace mgkl
