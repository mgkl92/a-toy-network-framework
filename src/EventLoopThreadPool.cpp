#include "EventLoopThreadPool.hpp"
#include "EventLoopThread.hpp"
#include "Logger.hpp"

#include <memory>

namespace mgkl {

EventLoopThreadPool::EventLoopThreadPool(EventLoop * baseLoop, const std::string & name):
    baseLoop_(baseLoop), name_(name), started_(false), numThreads_(0), next_(0) {
}

EventLoopThreadPool::~EventLoopThreadPool() {
}

void EventLoopThreadPool::start(const ThreadInitCallback & cb) {
    baseLoop_->assertInLoopThread();
    started_ = true;

    for (int i = 0; i < numThreads_; ++i) {
        char buf[name_.size() + 32];
        snprintf(buf, sizeof(buf), "%s%d", name_.c_str(), i);

        EventLoopThread * t = new EventLoopThread(cb, buf);
        threads_.push_back(std::unique_ptr<EventLoopThread>(t));
        loops_.push_back(t->startLoop());
    }

    // 仅包含 Main Reactor
    if (numThreads_ == 0 && cb) {
        cb(baseLoop_);
    }
}

EventLoop * EventLoopThreadPool::getNextLoop() {
    // next_ 是普通 int：安全性依赖"仅 base loop 线程调用"这一不变式
    baseLoop_->assertInLoopThread();

    EventLoop * loop = baseLoop_;

    if (!loops_.empty()) {
        loop = loops_[next_];
        ++next_;

        if (static_cast<size_t>(next_) >= loops_.size()) {
            next_ = 0;
        }
    }

    return loop;
}

std::vector<EventLoop *> EventLoopThreadPool::getAllLoops() {
    if (loops_.empty()) {
        return {
            baseLoop_
        };
    } else {
        return loops_;
    }
}

}  // namespace mgkl
