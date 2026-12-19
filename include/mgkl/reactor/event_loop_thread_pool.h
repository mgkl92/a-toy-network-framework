#ifndef MGKL_REACTOR_EVENT_LOOP_THREAD_POOL_H_
#define MGKL_REACTOR_EVENT_LOOP_THREAD_POOL_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "mgkl/base/non_copyable.h"
#include "mgkl/reactor/event_loop.h"
#include "mgkl/reactor/event_loop_thread.h"

namespace mgkl {

class EventLoop;
class EventLoopThread;

class EventLoopThreadPool : NonCopyable {
 public:
  using ThreadInitCallback = std::function<void(EventLoop*)>;

  EventLoopThreadPool(EventLoop* base_loop, const std::string& name_arg);

  ~EventLoopThreadPool();

  void SetThreadNum(int num_threads) { num_threads_ = num_threads; }

  void Start(const ThreadInitCallback& cb = ThreadInitCallback());

  EventLoop* GetNextLoop();

  std::vector<EventLoop*> GetAllLoops();

  bool Started() const { return started_; }

  const std::string Name() const { return name_; }

 private:
  EventLoop* base_loop_;

  std::string name_;

  bool started_;

  int num_threads_;

  int next_;

  std::vector<std::unique_ptr<EventLoopThread>> threads_;

  std::vector<EventLoop*> loops_;
};

}  // namespace mgkl

#endif  // MGKL_REACTOR_EVENT_LOOP_THREAD_POOL_H_
