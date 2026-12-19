#include "mgkl/reactor/event_loop_thread_pool.h"

#include <memory>

#include "mgkl/log/logger.h"
#include "mgkl/reactor/event_loop_thread.h"

namespace mgkl {

EventLoopThreadPool::EventLoopThreadPool(EventLoop* base_loop,
                                         const std::string& name)
    : base_loop_(base_loop),
      name_(name),
      started_(false),
      num_threads_(0),
      next_(0) {}

EventLoopThreadPool::~EventLoopThreadPool() {}

void EventLoopThreadPool::Start(const ThreadInitCallback& cb) {
  base_loop_->AssertInLoopThread();
  started_ = true;

  for (int i = 0; i < num_threads_; ++i) {
    const std::string thread_name = name_ + std::to_string(i);
    EventLoopThread* t = new EventLoopThread(cb, thread_name);
    threads_.push_back(std::unique_ptr<EventLoopThread>(t));
    loops_.push_back(t->StartLoop());
  }

  // 仅包含 Main Reactor
  if (num_threads_ == 0 && cb) {
    cb(base_loop_);
  }
}

EventLoop* EventLoopThreadPool::GetNextLoop() {
  // next_ 是普通 int：安全性依赖"仅 base loop 线程调用"这一不变式
  base_loop_->AssertInLoopThread();

  EventLoop* loop = base_loop_;

  if (!loops_.empty()) {
    loop = loops_[next_];
    ++next_;

    if (static_cast<size_t>(next_) >= loops_.size()) {
      next_ = 0;
    }
  }

  return loop;
}

std::vector<EventLoop*> EventLoopThreadPool::GetAllLoops() {
  if (loops_.empty()) {
    return {base_loop_};
  } else {
    return loops_;
  }
}

}  // namespace mgkl
