#pragma once

#include "AnyAddress.hpp"
#include "Callbacks.hpp"
#include "NonCopyable.hpp"

#include <memory>
#include <string>

namespace mgkl {

// HttpServer 的传输抽象：明文 TCP 与 TLS 分别实现。
// 明文实现直接转发 TcpConnection；TLS 实现在连接之上做 memory-BIO 加解密。
class HttpTransport: NonCopyable {
public:
    virtual ~HttpTransport() = default;

    virtual void setConnectionCallback(const ConnectionCallback & cb) = 0;

    virtual void setMessageCallback(const MessageCallback & cb) = 0;

    virtual void setThreadNum(int numThreads) = 0;

    virtual void start() = 0;

    virtual AnyAddress listenAddress() const = 0;

    virtual void send(const TcpConnectionPtr & conn, const std::string & data) = 0;

    virtual void shutdown(const TcpConnectionPtr & conn) = 0;

    virtual void forceClose(const TcpConnectionPtr & conn) = 0;
};

}  // namespace mgkl
