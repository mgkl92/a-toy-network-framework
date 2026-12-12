#pragma once

#include "AnyAddress.hpp"
#include "Connector.hpp"
#include "Callbacks.hpp"
#include "NonCopyable.hpp"

#include <atomic>
#include <memory>
#include <string>

namespace mgkl {

class EventLoop;
class TcpConnection;

// 出站 TCP 客户端。生命周期约定同 TcpServer：
// 在 loop 所在线程构造与销毁
class TcpClient: NonCopyable {
public:
    TcpClient(EventLoop * loop, const AnyAddress & serverAddr, std::string name);

    // serverName 支持 "1.2.3.4:80"、"[::1]:80"、"example.com:80"
    TcpClient(EventLoop * loop, const std::string & serverName, std::string name);

    ~TcpClient();

    void connect();

    void disconnect();

    void enableRetry() {
        retry_ = true;
    }

    bool connected() const;

    // 仅可在 loop 线程使用
    const TcpConnectionPtr & connection() const {
        return connPtr_;
    }

    void setConnectionCallback(const ConnectionCallback & cb) {
        connectionCallback_ = cb;
    }

    void setMessageCallback(const MessageCallback & cb) {
        messageCallback_ = cb;
    }

    void setWriteCompleteCallback(const WriteCompleteCallback & cb) {
        writeCompleteCallback_ = cb;
    }

private:
    void newConnection(int sockfd, const AnyAddress & peerAddr);
    void removeConnection(const TcpConnectionPtr & conn);
    void removeConnectionInLoop(const TcpConnectionPtr & conn);

    EventLoop * loop_;
    const std::string name_;
    std::shared_ptr<Connector> connector_;
    bool retry_;
    bool bStopFlag_ = false;  // 析构中：不再自动重连
    std::atomic_bool connected_;  // 用户线程可读
    int connectionCount_;
    TcpConnectionPtr connPtr_;

    ConnectionCallback connectionCallback_;
    MessageCallback messageCallback_;
    WriteCompleteCallback writeCompleteCallback_;
};

}  // namespace mgkl
