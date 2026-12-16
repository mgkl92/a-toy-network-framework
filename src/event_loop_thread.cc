#include "event_loop_thread.h"

#include "event_loop.h"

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
  EventLoop* loop = nullptr;
  {
    std::unique_lock<std::mutex> lock(mutex_);
    exiting_ = true;
    loop = loop_;
  }

  if (loop != nullptr) {
    loop->Quit();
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
    cond_.notify_one();
  }

  loop.Loop();
  std::unique_lock<std::mutex> lock(mutex_);
  loop_ = nullptr;
}

}  // namespace mgkl
