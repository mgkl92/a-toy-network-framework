#pragma once

#include "AnyAddress.hpp"
#include "NonCopyable.hpp"
#include "Timestamp.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>

namespace mgkl {

class Channel;
class EventLoop;

// 无连接 UDP 端点：绑定本地地址、非阻塞收包循环、按 peer 地址发送。
// 线程契约：构造/析构/start/setMessageCallback/sendTo 均须在所属 EventLoop
// 线程调用；消息回调也在该线程触发，data 仅在回调期间有效。
// 所有收包共用一个 64 KiB 栈缓冲。
class DgramEndpoint: NonCopyable {
public:
    using MessageCallback = std::function<void(const AnyAddress & peer, const char * data,
                                               size_t len, Timestamp receiveTime)>;

    DgramEndpoint(EventLoop * loop, const AnyAddress & bindAddr, std::string name);

    virtual ~DgramEndpoint();

    // 开始收包（幂等）
    void start();

    void sendTo(const AnyAddress & peer, const char * data, size_t len);

    void sendTo(const AnyAddress & peer, const std::string & data) {
        sendTo(peer, data.data(), data.size());
    }

    // bind 后（含 port=0 自动分配）的真实本地地址
    const AnyAddress & localAddress() const {
        return localAddr_;
    }

    void setMessageCallback(const MessageCallback & cb);

private:
    void handleRead(Timestamp receiveTime);

    EventLoop * loop_;
    const std::string name_;
    int fd_;
    AnyAddress localAddr_;
    std::unique_ptr<Channel> channel_;
    MessageCallback messageCallback_;
    bool reading_;
};

}  // namespace mgkl
