#include "Poller.hpp"
#include "EPollPoller.hpp"

namespace mgkl {

// Linux-only framework: epoll is the only backend. The Poller abstraction is
// kept for potential future backends (io_uring), but there is deliberately no
// poll(2) implementation, so this factory can never hand out a null poller.
Poller * Poller::newDefaultPoller(EventLoop * loop) {
    return new EPollPoller(loop);
}

}  // namespace mgkl
