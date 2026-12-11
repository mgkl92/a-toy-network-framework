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

Requires C++11 and pthread (Linux, epoll).
