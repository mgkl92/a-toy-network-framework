#ifndef MGKL_REACTOR_EVENT_LOOP_THREAD_H_
#define MGKL_REACTOR_EVENT_LOOP_THREAD_H_

#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>

#include "mgkl/base/non_copyable.h"
#include "mgkl/base/thread.h"

namespace mgkl {

class EventLoop;

class EventLoopThread : NonCopyable {
 public:
  using ThreadInitCallback = std::function<void(EventLoop*)>;

  EventLoopThread(const ThreadInitCallback& cb = ThreadInitCallback(),
                  const std::string& name = std::string());

  ~EventLoopThread();

  EventLoop* StartLoop();

 private:
  void ThreadFunc();

  EventLoop* loop_;

  bool exiting_;

  Thread thread_;

  std::mutex mutex_;

  std::condition_variable cond_;

  ThreadInitCallback callback_;
};

}  // namespace mgkl

#endif  // MGKL_REACTOR_EVENT_LOOP_THREAD_H_
