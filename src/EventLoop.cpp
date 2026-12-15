#include "EventLoop.hpp"
#include "Channel.hpp"
#include "Poller.hpp"
#include "Logger.hpp"

#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <fcntl.h>
#include <assert.h>
#include <errno.h>
#include <memory>
#include <string.h>

namespace mgkl {

// one Loop per Thread
static __thread EventLoop * t_loopInThisThread = nullptr;

// 默认超时时间：10s
static const int kPollTimeMs = 10000;

// 创建 wakeupFd 用来唤醒 Sub Reactor 来处理新的 Channel
int createEventfd() {
    int eventfd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);

    if (eventfd < 0) {
        LOG_FATAL("eventfd error:%d\n", errno);
    }

    return eventfd;
}

// 创建 100ms 周期 timerfd 用于驱动时间轮
static int createTimerfd() {
    int fd = ::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);

    if (fd < 0) {
        LOG_FATAL("timerfd_create error:%d\n", errno);
    }

    struct itimerspec howlong;
    memset(&howlong, 0, sizeof(howlong));
    // kTickUs 是微秒；timerfd 的 it_interval/it_value 使用纳秒
    const long tickNs = static_cast<long>(TimeWheel::kTickUs * 1000);
    howlong.it_interval = { 0, tickNs };
    howlong.it_value = { 0, tickNs };

    if (::timerfd_settime(fd, 0, &howlong, nullptr) != 0) {
        LOG_FATAL("timerfd_settime error:%d\n", errno);
    }

    return fd;
}

EventLoop::EventLoop():
    looping_(false),
    quit_(false),
    threadId_(CurrentThread::tid()),
    poller_(Poller::newDefaultPoller(this)),
    wakeupFd_(createEventfd()),
    wakeupChannel_(new Channel(this, wakeupFd_)),
    callingPendingFunctors_(false),
    timerfd_(createTimerfd()),
    timerChannel_(new Channel(this, timerfd_)) {
    LOG_DEBUG("EventLoop created %p in thread %d\n", this, threadId_);

    if (t_loopInThisThread) {
        LOG_FATAL("Another EventLoop %p exists in this thread %d\n", t_loopInThisThread, threadId_);
    } else {
        t_loopInThisThread = this;
    }

    // 保证 Main Reactor 能够唤醒 Sub Ractor
    // 设置 wapkeuFd 的事件类型及发生事件后的回调函数
    wakeupChannel_->setReadCallback(std::bind(&EventLoop::handleRead, this));
    wakeupChannel_->enableReading();

    timerChannel_->setReadCallback(std::bind(&EventLoop::onTimerTick, this));
    timerChannel_->enableReading();
}

EventLoop::~EventLoop() {
    assert(!looping_);

    {
        // 与 wakeup() 互斥：确认没有在途 write 后才能关 fd
        std::unique_lock<std::mutex> lock(mutex_);
        *aliveFlag_ = false;
    }

    wakeupChannel_->disableAll();
    wakeupChannel_->remove();
    timerChannel_->disableAll();
    timerChannel_->remove();

    ::close(timerfd_);
    ::close(wakeupFd_);
    t_loopInThisThread = nullptr;
}

void EventLoop::loop() {
    {
        std::unique_lock<std::mutex> lock(mutex_);
        looping_ = true;
    }
    // 注意：此处不再重置 quit_，quit() 先于 loop() 到达时循环立即退出

    LOG_INFO("EventLoop %p start looping\n", this);

    // 处理 loop() 启动前已入队的 functor（彼时 wakeup 因未 looping 被跳过）
    doPendingFunctors();

    while (!quit_) {
        activeChannels_.clear();

        pollReturnTime_ = poller_->poll(kPollTimeMs, &activeChannels_);

        // Poller 监听那些 Channel 有事件发生， 然后让 EventLoop 通知相应 Channel 进行事件处理
        for (Channel * channel : activeChannels_) {
            channel->handleEvent(pollReturnTime_);
        }

        // 执行当前 EventLoop 事件循环需要处理的回调操作
        doPendingFunctors();
    }

    // 退出前补跑一轮已入队的 functor（它们引用的对象由 shared_ptr 保活），
    // 避免静默丢弃；functor 在 quit 后再次自排队属于编程错误，不再执行
    doPendingFunctors();

    LOG_INFO("EventLoop %p stop looping.\n", this);

    {
        std::unique_lock<std::mutex> lock(mutex_);
        looping_ = false;
    }
}

void EventLoop::quit() {
    quit_ = true;

    // 如果在 Sub Ractor 中调用了 Main Reactor 的 quit 方法
    // 将会唤醒 Main Reactor
    if (!isInLoopThread()) {
        wakeup();
    }
}

void EventLoop::assertInLoopThread() {
    if (!isInLoopThread()) {
        LOG_FATAL("EventLoop::assertInLoopThread failed: loop %p is in thread %d, current is %d\n",
                  this, threadId_, CurrentThread::tid());
    }
}

void EventLoop::runInLoop(Functor cb) {
    if (isInLoopThread()) {
        cb();
    } else {
        queueInLoop(cb);
    }
}

void EventLoop::queueInLoop(Functor cb) {
    {
        std::unique_lock<std::mutex> lock(mutex_);
        pendingFunctors_.emplace_back(cb);
    }

    if (!isInLoopThread() || callingPendingFunctors_) {
        wakeup();
    }
}

void EventLoop::handleRead() {
    uint64_t one = 1;
    // 数据不重要，主要用于唤醒 Sub Reactor
    ssize_t n = read(wakeupFd_, &one, sizeof(one));
    if (n != sizeof(one)) {
        LOG_ERROR("EventLoop::handleRead() reads %lu bytes instead of 8\n", n);
    }
}

void EventLoop::wakeup() {
    std::unique_lock<std::mutex> lock(mutex_);

    // eventfd 仅在循环体存活期间有意义：loop 已退出则跳过写入，
    // 避免与 ~EventLoop 的 close 形成 fd 竞态。
    // loop() 入口与退出前都会补跑已入队 functor；退出后才入队的 functor
    // 由对象销毁统一释放（不再执行），因此这里的跳过不丢正常回调。
    if (!looping_) {
        return;
    }

    uint64_t one = 1;
    ssize_t n = ::write(wakeupFd_, &one, sizeof(one));

    if (n != static_cast<ssize_t>(sizeof(one))) {
        LOG_ERROR("EventLoop::wakeup() writes %zd bytes instead of 8\n", n);
    }
}

void EventLoop::updateChannel(Channel * channel) {
    poller_->updateChannel(channel);
}

void EventLoop::removeChannel(Channel * channel) {
    poller_->removeChannel(channel);
}

bool EventLoop::hasChannel(Channel * channel) {
    return poller_->hasChannel(channel);
}

void EventLoop::doPendingFunctors() {
    std::vector<Functor> functors;
    callingPendingFunctors_ = true;

    {
        std::unique_lock<std::mutex> lock(mutex_);
        functors.swap(pendingFunctors_);
    }

    for (const Functor & functor : functors) {
        functor();
    }

    callingPendingFunctors_ = false;
}

void EventLoop::onTimerTick() {
    uint64_t ticks = 0;
    ssize_t n = ::read(timerfd_, &ticks, sizeof(ticks));

    if (n != static_cast<ssize_t>(sizeof(ticks))) {
        LOG_ERROR("EventLoop::onTimerTick reads %zd instead of 8\n", n);
        return;
    }

    // 线程被长时间占用时可能欠下多个 tick，逐个补进（上限防雪崩）
    const uint64_t kMaxCatchup = 100;

    if (ticks > kMaxCatchup) {
        LOG_ERROR("EventLoop timerfd missed %lu ticks, clamped\n", static_cast<unsigned long>(ticks - kMaxCatchup));
        ticks = kMaxCatchup;
    }

    for (uint64_t i = 0; i < ticks; ++i) {
        timeWheel_.advanceOneTick();
    }
}

EventLoop::TimerId EventLoop::runAfter(double delaySeconds, Functor cb) {
    assertInLoopThread();
    return timeWheel_.schedule(static_cast<int64_t>(delaySeconds * 1e6), std::move(cb));
}

EventLoop::TimerId EventLoop::runEvery(double intervalSeconds, Functor cb) {
    assertInLoopThread();
    const int64_t intervalUs = static_cast<int64_t>(intervalSeconds * 1e6);
    return timeWheel_.schedule(intervalUs, std::move(cb),
                               [intervalUs]() { return intervalUs; });
}

EventLoop::TimerId EventLoop::runAt(Timestamp when, Functor cb) {
    assertInLoopThread();
    int64_t delayUs = when.microSecondsSinceEpoch() - Timestamp::now().microSecondsSinceEpoch();
    return timeWheel_.schedule(delayUs, std::move(cb));
}

void EventLoop::cancel(TimerId id) {
    assertInLoopThread();
    timeWheel_.cancel(id);
}

EventLoop::TimerId EventLoop::runDailyAt(int hour, int min, int sec, Functor cb) {
    assertInLoopThread();
    auto nextDelay = [hour, min, sec]() {
        return detail::nextDailyDelayUs(hour, min, sec, ::time(nullptr));
    };
    return timeWheel_.schedule(nextDelay(), std::move(cb), nextDelay);
}

EventLoop::TimerId EventLoop::runWeeklyAt(int dayMask, int hour, int min, int sec, Functor cb) {
    assertInLoopThread();
    auto nextDelay = [dayMask, hour, min, sec]() {
        return detail::nextWeeklyDelayUs(dayMask, hour, min, sec, ::time(nullptr));
    };
    return timeWheel_.schedule(nextDelay(), std::move(cb), nextDelay);
}

EventLoop::TimerId EventLoop::runMonthlyAt(int day, int hour, int min, int sec, Functor cb) {
    assertInLoopThread();
    auto nextDelay = [day, hour, min, sec]() {
        return detail::nextMonthlyDelayUs(day, hour, min, sec, ::time(nullptr));
    };
    return timeWheel_.schedule(nextDelay(), std::move(cb), nextDelay);
}

EventLoop::TimerId EventLoop::runYearlyAt(int month, int day, int hour, int min, int sec, Functor cb) {
    assertInLoopThread();
    auto nextDelay = [month, day, hour, min, sec]() {
        return detail::nextYearlyDelayUs(month, day, hour, min, sec, ::time(nullptr));
    };
    return timeWheel_.schedule(nextDelay(), std::move(cb), nextDelay);
}

}  // namespace mgkl
