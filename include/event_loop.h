#ifndef MGKL_INCLUDE_EVENT_LOOP_H_
#define MGKL_INCLUDE_EVENT_LOOP_H_

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "current_thread.h"
#include "non_copyable.h"
#include "time_wheel.h"
#include "timestamp.h"

namespace mgkl {

class Channel;
class Poller;

// 事件循环类 (Reactor)
// One Poller Per Thread
// 使用主从 Reactor 模型时，要保证 Main Reactor 与 Sub Reactor 之间的通信
class EventLoop : NonCopyable {
 public:
  using Functor = std::function<void()>;

  EventLoop();

  ~EventLoop();

  // 开始事件循环
  void Loop();

  // 退出事件循环
  void Quit();

  Timestamp PollReturnTime() const { return poll_return_time_; }

  // 在当前 EventLoop 中执行回调函数
  void RunInLoop(Functor cb);

  // 将回调函数放入到队列，唤醒 EventLoop 所在线程并执行回调函数
  void QueueInLoop(Functor cb);

  // 通过 eventfd 唤醒 EventLoop 所在线程
  void Wakeup();

  // 交由 EPollPoler 更新相应 Channel 的状态
  void UpdateChannel(Channel* channel);

  void RemoveChannel(Channel* channel);

  bool HasChannel(Channel* channel);

  // 判断 EventLoop 对象是否在自己线程内
  bool IsInLoopThread() const { return thread_id_ == current_thread::Tid(); }

  // 供脱离 loop 生命周期不可控的线程（如 DNS 解析线程）在 QueueInLoop 前检查；
  // 旗标由 shared_ptr 保活，读它永远安全，但不消除"检查后销毁"的固有竞态窗口，
  // 使用方必须同时保证对象图（Connector 等）先于 loop 停止被停止
  const std::shared_ptr<std::atomic_bool>& AliveFlag() const {
    return alive_flag_;
  }

  // 断言调用发生在 loop 所在线程（跨线程状态篡改的第一道防线）
  // 约定：线程亲和性违规用本函数（LOG_FATAL，release 下仍生效）；
  // 程序性状态不变式用 assert()（仅 debug）。两套机制各有分工，见 README
  void AssertInLoopThread();

  // ---- 定时器门面（均要求 loop 线程调用，语义与 muduo 对齐）----
  using TimerId = TimeWheel::TimerId;
  static constexpr TimerId kInvalidTimer = TimeWheel::kInvalidTimerId;

  TimerId RunAfter(double delay_seconds, Functor cb);

  // intervalSeconds 周期重复；回调内 cancel(id) 可终止后续
  TimerId RunEvery(double interval_seconds, Functor cb);

  TimerId RunAt(Timestamp when, Functor cb);

  void Cancel(TimerId id);

  // ---- 墙钟调度（系统本地时区，逐次用 mktime 重算下一次发生点）
  // DST 前进日（本地钟跳过 02:00-03:00 这类区间）：mktime 归一化把不可存在的
  // 发生点顺延到跳变之后当日触发一次；回退日（同一墙钟时间出现两次）：
  // 只在先发生的时刻触发一次，不重复执行 ----
  // dayMask: bit0=周日...bit6=周六，0 视为每天；day=0 表示月末
  TimerId RunDailyAt(int hour, int min, int sec, Functor cb);
  TimerId RunWeeklyAt(int day_mask, int hour, int min, int sec, Functor cb);
  TimerId RunMonthlyAt(int day, int hour, int min, int sec, Functor cb);
  TimerId RunYearlyAt(int month, int day, int hour, int min, int sec,
                      Functor cb);

 private:
  void HandleRead();

  // timerfd tick 驱动时间轮
  void OnTimerTick();

  // 执行上层回调函数
  void DoPendingFunctors();

  using ChannelList = std::vector<Channel*>;

  std::atomic_bool looping_;

  std::atomic_bool quit_;

  // 标识 EventLoop 所属线程
  const pid_t thread_id_;

  // 返回事件发生时间戳
  Timestamp poll_return_time_;
  std::unique_ptr<Poller> poller_;

  //  当 Main Ractor 获取新的 Channel 时，以轮询方式选择一个 Sub Reactor 并
  //  wakeupFd_ 将其唤醒来处理 Channel
  int wakeup_fd_;
  std::unique_ptr<Channel> wakeup_channel_;

  ChannelList active_channels_;

  // 标识当前 EventLoop 是否有需要执行的回调函数
  std::atomic_bool calling_pending_functors_;

  // 存储 EventLoop 需要执行的回调函数
  std::vector<Functor> pending_functors_;

  // 保护对 pendingFunctor_ 的访问
  std::mutex mutex_;

  std::shared_ptr<std::atomic_bool> alive_flag_{
      std::make_shared<std::atomic_bool>(true)};

  // 层级时间轮 + 周期 timerfd 驱动
  TimeWheel time_wheel_;
  int timerfd_;
  std::unique_ptr<Channel> timer_channel_;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_EVENT_LOOP_H_
