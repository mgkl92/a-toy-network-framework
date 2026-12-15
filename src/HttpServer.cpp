#include "HttpServer.hpp"
#include "Buffer.hpp"
#include "EventLoop.hpp"
#include "Logger.hpp"
#include "TcpConnection.hpp"
#include "TcpServer.hpp"

#include <algorithm>
#include <utility>

namespace mgkl {

namespace {

class TcpServerTransport: public HttpTransport {
public:
    TcpServerTransport(EventLoop * loop, const AnyAddress & listenAddr, std::string name):
        server_(loop, listenAddr, name) {
        server_.setConnectionCallback([this](const TcpConnectionPtr & conn) {
            if (connectionCallback_) {
                connectionCallback_(conn);
            }
        });
        server_.setMessageCallback([this](const TcpConnectionPtr & conn, Buffer * buf,
                                          Timestamp receiveTime) {
            if (messageCallback_) {
                messageCallback_(conn, buf, receiveTime);
            }
        });
    }

    void setConnectionCallback(const ConnectionCallback & cb) override {
        connectionCallback_ = cb;
    }

    void setMessageCallback(const MessageCallback & cb) override {
        messageCallback_ = cb;
    }

    void setThreadNum(int numThreads) override {
        server_.setThreadNum(numThreads);
    }

    void start() override {
        server_.start();
    }

    AnyAddress listenAddress() const override {
        return server_.listenAddress();
    }

    void send(const TcpConnectionPtr & conn, const std::string & data) override {
        conn->send(data);
    }

    void shutdown(const TcpConnectionPtr & conn) override {
        conn->shutdown();
    }

    void forceClose(const TcpConnectionPtr & conn) override {
        conn->forceClose();
    }

private:
    ConnectionCallback connectionCallback_;
    MessageCallback messageCallback_;
    TcpServer server_;
};

}  // namespace

HttpServer::HttpServer(EventLoop * loop, const AnyAddress & listenAddr, std::string name):
    HttpServer(loop, std::unique_ptr<HttpTransport>(
                         new TcpServerTransport(loop, listenAddr, std::move(name)))) {}

HttpServer::HttpServer(EventLoop * loop, std::unique_ptr<HttpTransport> transport):
    loop_(loop),
    keepAliveTimeout_(60.0),
    idleTimerId_(EventLoop::kInvalidTimer),
    transport_(std::move(transport)) {
    loop_->assertInLoopThread();

    transport_->setConnectionCallback([this](const TcpConnectionPtr & conn) {
        onConnection(conn);
    });
    transport_->setMessageCallback([this](const TcpConnectionPtr & conn, Buffer * buf,
                                          Timestamp receiveTime) {
        onMessage(conn, buf, receiveTime);
    });
}

HttpServer::~HttpServer() {
    loop_->assertInLoopThread();

    if (idleTimerId_ != EventLoop::kInvalidTimer) {
        loop_->cancel(idleTimerId_);
    }
}

void HttpServer::setThreadNum(int numThreads) {
    transport_->setThreadNum(numThreads);
}

void HttpServer::start() {
    transport_->start();

    if (keepAliveTimeout_ > 0.0) {
        const double interval = std::max(0.1, std::min(1.0, keepAliveTimeout_ / 2.0));
        idleTimerId_ = loop_->runEvery(interval, [this]() {
            checkIdle();
        });
    }
}

void HttpServer::onConnection(const TcpConnectionPtr & conn) {
    std::lock_guard<std::mutex> lock(mutex_);

    if (conn->connected()) {
        peers_[conn.get()] = PeerState { conn, std::chrono::steady_clock::now() };
    } else {
        peers_.erase(conn.get());
    }
}

void HttpServer::onMessage(const TcpConnectionPtr & conn, Buffer * buf, Timestamp receiveTime) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = peers_.find(conn.get());

        if (it != peers_.end()) {
            it->second.lastActive = std::chrono::steady_clock::now();
        }
    }

    bool closeAfterReply = false;

    const bool ok = codec_.decode(*buf, receiveTime, [&](const CodecMessage & message, Timestamp) {
        if (closeAfterReply) {
            return;  // Connection: close 后忽略残留的 pipelined 请求
        }

        HttpRequest request;

        if (!request.parse(message.payload)) {
            sendError(conn, 400);
            closeAfterReply = true;
            return;
        }

        HttpResponse response;

        if (handler_) {
            handler_(request, &response);
        } else {
            response.setStatus(404);
            response.setBody("not found\n");
        }

        if (!request.keepAlive()) {
            response.setCloseConnection(true);
        }

        transport_->send(conn, codec_.encode(CodecMessage { 0, response.toString() }));

        if (!request.keepAlive() || response.closeConnection()) {
            closeAfterReply = true;
        }
    });

    if (!ok) {
        LOG_ERROR("HttpServer: protocol error from %s", conn->peerAddress().toIpPort().c_str());
        sendError(conn, 400);
        closeAfterReply = true;
    }

    if (closeAfterReply) {
        transport_->shutdown(conn);
    }
}

void HttpServer::sendError(const TcpConnectionPtr & conn, int status) {
    HttpResponse response;
    response.setStatus(status);
    response.setCloseConnection(true);
    response.setBody("bad request\n");
    transport_->send(conn, codec_.encode(CodecMessage { 0, response.toString() }));
}

void HttpServer::checkIdle() {
    const auto now = std::chrono::steady_clock::now();
    const auto timeout = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(keepAliveTimeout_));
    std::vector<TcpConnectionPtr> idle;

    {
        std::lock_guard<std::mutex> lock(mutex_);

        for (auto it = peers_.begin(); it != peers_.end();) {
            TcpConnectionPtr conn = it->second.conn.lock();

            if (!conn) {
                it = peers_.erase(it);
            } else if (now - it->second.lastActive >= timeout) {
                idle.push_back(conn);
                it = peers_.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (const TcpConnectionPtr & conn : idle) {
        LOG_INFO("HttpServer: closing idle keep-alive connection %s", conn->name().c_str());
        transport_->forceClose(conn);
    }
}

}  // namespace mgkl
