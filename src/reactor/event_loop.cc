#include "mgkl/reactor/event_loop.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

#include <memory>

#include "mgkl/log/logger.h"
#include "mgkl/reactor/channel.h"
#include "mgkl/reactor/poller.h"

namespace mgkl {

// one Loop per Thread
static __thread EventLoop* t_loop_in_this_thread = nullptr;

// 默认超时时间：10s
static const int kPollTimeMs = 10000;

// 创建 wakeupFd 用来唤醒 Sub Reactor 来处理新的 Channel
int CreateEventfd(int* saved_errno) {
  const int eventfd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

  if (eventfd < 0 && saved_errno) {
    *saved_errno = errno;
  }

  return eventfd;
}

// 创建 100ms 周期 timerfd 用于驱动时间轮
static int CreateTimerfd(int* saved_errno) {
  const int fd = ::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);

  if (fd < 0) {
    if (saved_errno) {
      *saved_errno = errno;
    }

    return -1;
  }

  struct itimerspec howlong;
  memset(&howlong, 0, sizeof(howlong));
  // kTickUs 是微秒；timerfd 的 it_interval/it_value 使用纳秒
  const long tick_ns = static_cast<long>(TimeWheel::kTickUs * 1000);
  howlong.it_interval = {0, tick_ns};
  howlong.it_value = {0, tick_ns};

  if (::timerfd_settime(fd, 0, &howlong, nullptr) != 0) {
    if (saved_errno) {
      *saved_errno = errno;
    }

    ::close(fd);
    return -1;
  }

  return fd;
}

EventLoop::EventLoop()
    : EventLoop(
          [](EventLoop* loop) { return Poller::NewDefaultPoller(loop); }) {}

EventLoop::EventLoop(PollerFactory factory)
    : EventLoop(std::move(factory), MakeSystemWallClock()) {}

EventLoop::EventLoop(PollerFactory factory,
                     std::shared_ptr<WallClock> wall_clock)
    : looping_(false),
      quit_(false),
      thread_id_(current_thread::Tid()),
      poller_(factory(this)),
      wakeup_fd_(-1),
      wakeup_channel_(nullptr),
      calling_pending_functors_(false),
      wall_clock_(std::move(wall_clock)),
      timerfd_(-1),
      timer_channel_(nullptr) {
  poster_ = std::shared_ptr<Poster>(new Poster(this));

  if (!wall_clock_) {
    wall_clock_ = MakeSystemWallClock();
  }

  if (!poller_ || !poller_->Ok()) {
    error_ = poller_ ? poller_->Error()
                     : Status::Failure(ErrorCode::kEventLoopInit, ENOMEM);
    return;
  }

  int saved_errno = 0;
  wakeup_fd_ = CreateEventfd(&saved_errno);

  if (wakeup_fd_ < 0) {
    error_ = Status::Failure(ErrorCode::kEventLoopInit, saved_errno);
    return;
  }

  timerfd_ = CreateTimerfd(&saved_errno);

  if (timerfd_ < 0) {
    ::close(wakeup_fd_);
    wakeup_fd_ = -1;
    error_ = Status::Failure(ErrorCode::kEventLoopInit, saved_errno);
    return;
  }

  LOG_DEBUG("EventLoop created %p in thread %d\n", this, threadId_);

  if (t_loop_in_this_thread) {
    LOG_FATAL("Another EventLoop %p exists in this thread %d\n",
              t_loop_in_this_thread, thread_id_);
  } else {
    t_loop_in_this_thread = this;
  }

  // 保证 Main Reactor 能够唤醒 Sub Ractor
  // 设置 wapkeuFd 的事件类型及发生事件后的回调函数
  wakeup_channel_.reset(new Channel(this, wakeup_fd_));
  wakeup_channel_->SetReadCallback(std::bind(&EventLoop::HandleRead, this));
  wakeup_channel_->EnableReading();

  timer_channel_.reset(new Channel(this, timerfd_));
  timer_channel_->SetReadCallback(std::bind(&EventLoop::OnTimerTick, this));
  timer_channel_->EnableReading();
}

EventLoop::~EventLoop() {
  assert(!looping_);

  {
    // 与 Poster::Post 互斥：关闭投递口后再销毁 loop 资源
    std::lock_guard<std::mutex> lock(poster_->mutex_);
    poster_->alive_ = false;
    poster_->loop_ = nullptr;
  }

  if (wakeup_channel_) {
    wakeup_channel_->DisableAll();
    wakeup_channel_->Remove();
  }

  if (timer_channel_) {
    timer_channel_->DisableAll();
    timer_channel_->Remove();
  }

  if (timerfd_ >= 0) {
    ::close(timerfd_);
  }

  if (wakeup_fd_ >= 0) {
    ::close(wakeup_fd_);
  }

  if (t_loop_in_this_thread == this) {
    t_loop_in_this_thread = nullptr;
  }
}

void EventLoop::Loop() {
  if (!error_.Ok()) {
    LOG_ERROR("EventLoop not initialized, skip Loop()");
    return;
  }

  {
    std::unique_lock<std::mutex> lock(mutex_);
    looping_ = true;
  }
  // 注意：此处不再重置 quit_，quit() 先于 loop() 到达时循环立即退出

  LOG_INFO("EventLoop %p start looping\n", this);

  // 处理 loop() 启动前已入队的 functor（彼时 wakeup 因未 looping 被跳过）
  DoPendingFunctors();

  while (!quit_) {
    active_channels_.clear();

    poll_return_time_ = poller_->Poll(kPollTimeMs, &active_channels_);

    // Poller 监听那些 Channel 有事件发生， 然后让 EventLoop 通知相应 Channel
    // 进行事件处理
    for (Channel* channel : active_channels_) {
      channel->HandleEvent(poll_return_time_);
    }

    // 执行当前 EventLoop 事件循环需要处理的回调操作
    DoPendingFunctors();
  }

  // 退出前补跑一轮已入队的 functor（它们引用的对象由 shared_ptr 保活），
  // 避免静默丢弃；functor 在 quit 后再次自排队属于编程错误，不再执行
  DoPendingFunctors();

  LOG_INFO("EventLoop %p stop looping.\n", this);

  {
    std::unique_lock<std::mutex> lock(mutex_);
    looping_ = false;
  }
}

void EventLoop::Quit() {
  quit_ = true;

  // 如果在 Sub Ractor 中调用了 Main Reactor 的 quit 方法
  // 将会唤醒 Main Reactor
  if (!IsInLoopThread()) {
    Wakeup();
  }
}

bool EventLoop::Poster::Post(Functor cb) {
  std::lock_guard<std::mutex> lock(mutex_);

  if (!alive_ || loop_ == nullptr) {
    return false;
  }

  loop_->QueueInLoop(std::move(cb));
  return true;
}

void EventLoop::AssertInLoopThread() {
  if (!IsInLoopThread()) {
    LOG_FATAL(
        "EventLoop::assertInLoopThread failed: loop %p is in thread %d, "
        "current is %d\n",
        this, thread_id_, current_thread::Tid());
  }
}

void EventLoop::RunInLoop(Functor cb) {
  if (IsInLoopThread()) {
    cb();
  } else {
    QueueInLoop(cb);
  }
}

void EventLoop::QueueInLoop(Functor cb) {
  {
    std::unique_lock<std::mutex> lock(mutex_);
    pending_functors_.emplace_back(cb);
  }

  if (!IsInLoopThread() || calling_pending_functors_) {
    Wakeup();
  }
}

void EventLoop::HandleRead() {
  uint64_t one = 1;
  // 数据不重要，主要用于唤醒 Sub Reactor
  ssize_t n = read(wakeup_fd_, &one, sizeof(one));
  if (n != sizeof(one)) {
    LOG_ERROR("EventLoop::handleRead() reads %lu bytes instead of 8\n", n);
  }
}

void EventLoop::Wakeup() {
  std::unique_lock<std::mutex> lock(mutex_);

  // eventfd 仅在循环体存活期间有意义：loop 已退出则跳过写入，
  // 避免与 ~EventLoop 的 close 形成 fd 竞态。
  // loop() 入口与退出前都会补跑已入队 functor；退出后才入队的 functor
  // 由对象销毁统一释放（不再执行），因此这里的跳过不丢正常回调。
  if (!looping_) {
    return;
  }

  uint64_t one = 1;
  ssize_t n = ::write(wakeup_fd_, &one, sizeof(one));

  if (n != static_cast<ssize_t>(sizeof(one))) {
    LOG_ERROR("EventLoop::wakeup() writes %zd bytes instead of 8\n", n);
  }
}

void EventLoop::UpdateChannel(Channel* channel) {
  poller_->UpdateChannel(channel);
}

void EventLoop::RemoveChannel(Channel* channel) {
  poller_->RemoveChannel(channel);
}

bool EventLoop::HasChannel(Channel* channel) {
  return poller_->HasChannel(channel);
}

void EventLoop::DoPendingFunctors() {
  std::vector<Functor> functors;
  calling_pending_functors_ = true;

  {
    std::unique_lock<std::mutex> lock(mutex_);
    functors.swap(pending_functors_);
  }

  for (const Functor& functor : functors) {
    functor();
  }

  calling_pending_functors_ = false;
}

void EventLoop::OnTimerTick() {
  uint64_t ticks = 0;
  ssize_t n = ::read(timerfd_, &ticks, sizeof(ticks));

  if (n != static_cast<ssize_t>(sizeof(ticks))) {
    LOG_ERROR("EventLoop::onTimerTick reads %zd instead of 8\n", n);
    return;
  }

  // 线程被长时间占用时可能欠下多个 tick，逐个补进（上限防雪崩）
  const uint64_t kMaxCatchup = 100;

  if (ticks > kMaxCatchup) {
    LOG_ERROR("EventLoop timerfd missed %lu ticks, clamped\n",
              static_cast<unsigned long>(ticks - kMaxCatchup));
    ticks = kMaxCatchup;
  }

  for (uint64_t i = 0; i < ticks; ++i) {
    time_wheel_.AdvanceOneTick();
  }
}

EventLoop::TimerId EventLoop::RunAfter(double delay_seconds, Functor cb) {
  AssertInLoopThread();
  return time_wheel_.Schedule(static_cast<int64_t>(delay_seconds * 1e6),
                              std::move(cb));
}

EventLoop::TimerId EventLoop::RunEvery(double interval_seconds, Functor cb) {
  AssertInLoopThread();
  const int64_t interval_us = static_cast<int64_t>(interval_seconds * 1e6);
  return time_wheel_.Schedule(interval_us, std::move(cb),
                              [interval_us]() { return interval_us; });
}

EventLoop::TimerId EventLoop::RunAt(Timestamp when, Functor cb) {
  AssertInLoopThread();
  int64_t delay_us =
      when.MicroSecondsSinceEpoch() - Timestamp::Now().MicroSecondsSinceEpoch();
  return time_wheel_.Schedule(delay_us, std::move(cb));
}

void EventLoop::Cancel(TimerId id) {
  AssertInLoopThread();
  time_wheel_.Cancel(id);
}

EventLoop::TimerId EventLoop::RunDailyAt(int hour, int min, int sec,
                                         Functor cb) {
  AssertInLoopThread();
  auto clock = wall_clock_;
  auto next_delay = [clock, hour, min, sec]() {
    return clock->NextDailyDelayUs(hour, min, sec);
  };
  return time_wheel_.Schedule(next_delay(), std::move(cb), next_delay);
}

EventLoop::TimerId EventLoop::RunWeeklyAt(int day_mask, int hour, int min,
                                          int sec, Functor cb) {
  AssertInLoopThread();
  auto clock = wall_clock_;
  auto next_delay = [clock, day_mask, hour, min, sec]() {
    return clock->NextWeeklyDelayUs(day_mask, hour, min, sec);
  };
  return time_wheel_.Schedule(next_delay(), std::move(cb), next_delay);
}

EventLoop::TimerId EventLoop::RunMonthlyAt(int day, int hour, int min, int sec,
                                           Functor cb) {
  AssertInLoopThread();
  auto clock = wall_clock_;
  auto next_delay = [clock, day, hour, min, sec]() {
    return clock->NextMonthlyDelayUs(day, hour, min, sec);
  };
  return time_wheel_.Schedule(next_delay(), std::move(cb), next_delay);
}

EventLoop::TimerId EventLoop::RunYearlyAt(int month, int day, int hour, int min,
                                          int sec, Functor cb) {
  AssertInLoopThread();
  auto clock = wall_clock_;
  auto next_delay = [clock, month, day, hour, min, sec]() {
    return clock->NextYearlyDelayUs(month, day, hour, min, sec);
  };
  return time_wheel_.Schedule(next_delay(), std::move(cb), next_delay);
}

}  // namespace mgkl
