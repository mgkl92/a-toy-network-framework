#pragma once

#include "AnyAddress.hpp"
#include "HttpCodec.hpp"
#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include "EventLoop.hpp"
#include "HttpTransport.hpp"
#include "NonCopyable.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace mgkl {

// HTTP/1.1 服务器：HttpCodec 负责消息边界，本类负责路由、keep-alive、
// pipelining 顺序响应与空闲连接回收；传输由 HttpTransport 注入。
// 线程契约：构造/析构/start 在 EventLoop 线程；handler 在连接所属 IO 线程。
class HttpServer: NonCopyable {
public:
    using Handler = std::function<void(const HttpRequest &, HttpResponse *)>;

    HttpServer(EventLoop * loop, const AnyAddress & listenAddr, std::string name);

    // TLS/自定义传输入口：transport 生命周期归 HttpServer
    HttpServer(EventLoop * loop, std::unique_ptr<HttpTransport> transport);

    ~HttpServer();

    void setThreadNum(int numThreads);

    void setHttpCallback(const Handler & handler) {
        handler_ = handler;
    }

    // <=0 关闭空闲回收
    void setKeepAliveTimeout(double seconds) {
        keepAliveTimeout_ = seconds;
    }

    void start();

    AnyAddress listenAddress() const {
        return transport_->listenAddress();
    }

private:
    void onConnection(const TcpConnectionPtr & conn);
    void onMessage(const TcpConnectionPtr & conn, Buffer * buf, Timestamp receiveTime);
    void checkIdle();
    void sendError(const TcpConnectionPtr & conn, int status);

    struct PeerState {
        std::weak_ptr<TcpConnection> conn;
        std::chrono::steady_clock::time_point lastActive;
    };

    EventLoop * loop_;
    HttpCodec codec_;
    Handler handler_;
    double keepAliveTimeout_;
    EventLoop::TimerId idleTimerId_;
    std::mutex mutex_;
    std::unordered_map<const TcpConnection *, PeerState> peers_;
    std::unique_ptr<HttpTransport> transport_;
};

}  // namespace mgkl
