#include <memory>

#include "mgkl/reactor/epoll_poller.h"
#include "mgkl/reactor/poller.h"

namespace mgkl {

// Linux-only framework: epoll is the only backend. The Poller abstraction is
// kept for potential future backends (io_uring), but there is deliberately no
// poll(2) implementation, so this factory can never hand out a null poller.
std::unique_ptr<Poller> Poller::NewDefaultPoller(EventLoop* loop) {
  return std::unique_ptr<Poller>(new EPollPoller(loop));
}

}  // namespace mgkl
