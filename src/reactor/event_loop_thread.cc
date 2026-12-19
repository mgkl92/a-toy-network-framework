#include "mgkl/reactor/event_loop_thread.h"

#include "mgkl/reactor/event_loop.h"

namespace mgkl {

EventLoopThread::EventLoopThread(const ThreadInitCallback& cb,
                                 const std::string& name)
    : loop_(nullptr),
      exiting_(false),
      thread_(std::bind(&EventLoopThread::ThreadFunc, this), name),
      mutex_(),
      cond_(),
      callback_(cb) {}

EventLoopThread::~EventLoopThread() {
  {
    std::unique_lock<std::mutex> lock(mutex_);
    exiting_ = true;

    // 持锁 Quit，避免线程刚清空 loop_ 并销毁栈上 EventLoop 后再解引用
    if (loop_ != nullptr) {
      loop_->Quit();
    }
  }

  if (thread_.Started()) {
    thread_.Join();
  }
}

EventLoop* EventLoopThread::StartLoop() {
  thread_.Start();

  EventLoop* loop = nullptr;
  {
    std::unique_lock<std::mutex> lock(mutex_);
    cond_.wait(lock, [this]() { return loop_ != nullptr; });
    loop = loop_;
  }

  return loop;
}

void EventLoopThread::ThreadFunc() {
  EventLoop loop;

  if (callback_) {
    callback_(&loop);
  }

  {
    std::unique_lock<std::mutex> lock(mutex_);
    loop_ = &loop;
    if (exiting_) {
      loop.Quit();
    }
    cond_.notify_one();
  }

  loop.Loop();
  std::unique_lock<std::mutex> lock(mutex_);
  loop_ = nullptr;
}

}  // namespace mgkl
