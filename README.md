# a-toy-network-framework

A toy, muduo-style C++ network library for learning purposes.

Initial code is imported from my earlier learning project `muduo-mgkl`
(`include/`, `src/`, `example/`), and will be continuously optimized from here.

## Layout

- `include/` — public headers (EventLoop, Channel, EPollPoller, TcpServer, TcpConnection, Buffer, ...)
- `src/` — implementation
- `example/` — demo server

## Build

```sh
mkdir build && cd build
cmake .. && make
```

Requires C++17 and pthread (Linux, epoll).

## Milestone log

### M1 — Kernel bug fixes (feat/m1)

**Problem:** the imported baseline had crash-class defects: writes on closed
peers killed the process (SIGPIPE), `send()` passed a dangling `const char*`
across threads, poll errors spun, `quit()` could be swallowed, the poller
factory could return null, `LOG_FATAL` didn't terminate, and `channels_`
accumulated dangling `Channel*` entries.

**Approach:** three fix commits — crashes (`MSG_NOSIGNAL`/`SIG_IGN` belt,
payload copy + `shared_from_this` pinning, abort-on-FATAL, null-safe join),
lifecycle logic (write-drain state machine, `sendFile` fd ownership via
`Socket` with deferred continuation instead of busy re-queue, error paths now
tear down, EPOLL_CTL_DEL erases poller entries), thread affinity
(`assertInLoopThread` across Channel/TcpConnection/TcpServer, `localtime_r`,
atomic log level).

**Evidence:** mixed concurrent workload (file sends, backpressured big sends,
abrupt RST closes — 24 connections over 3 rounds) under ThreadSanitizer:
**0 warnings**, server alive, sendfile output md5-identical, echo intact.
Note: the sanitizer/build options and a reproducible stress harness are an M2
deliverable; the M1 run used a throwaway fixture (`-fsanitize=thread`, manual
build).
