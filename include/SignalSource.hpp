#pragma once

#include "Channel.hpp"
#include "NonCopyable.hpp"

#include <signal.h>

#include <functional>
#include <memory>
#include <vector>

namespace mgkl {

class EventLoop;

// signalfd 信号通道：把信号并入 epoll 事件流（Linux-only 红利）
// 构造时会将 sigs 加入进程信号掩码（阻塞常规投递），此后信号只经
// EventLoop 线程分发 —— 回调天然单线程，无需加锁
// 约定：SignalSource 必须构造/析构于其 loop 所在线程
class SignalSource: NonCopyable {
public:
    using SignalCallback = std::function<void(int sig)>;

    SignalSource(EventLoop * loop, const std::vector<int> & sigs, SignalCallback cb);

    ~SignalSource();

private:
    void handleRead();

    EventLoop * loop_;
    int fd_;
    std::unique_ptr<Channel> channel_;
    SignalCallback cb_;
};

}  // namespace mgkl
