#include "TcpServer.hpp"
#include "Logger.hpp"
#include "SignalSource.hpp"

#include <string>

using namespace mgkl;

class EchoServer {
public:
    EchoServer(EventLoop * loop, const AnyAddress & addr, const std::string & name):
        server_(loop, addr, name),
        loop_(loop) {
        server_.setConnectionCallback(std::bind(&EchoServer::onConnection, this, std::placeholders::_1));

        server_.setMessageCallback(std::bind(&EchoServer::onMessage, this, std::placeholders::_1, std::placeholders::_2, std::placeholders::_3));

        server_.setThreadNum(3);
    }

    void start() {
        server_.start();
    }

private:
    void onConnection(const TcpConnectionPtr & conn) {
        if (conn->connected()) {
            LOG_INFO("Connection UP : %s", conn->peerAddress().toIpPort().c_str());
        } else {
            LOG_INFO("Connection DOWN : %s", conn->peerAddress().toIpPort().c_str());
        }
    }

    void onMessage(const TcpConnectionPtr & conn, Buffer * buf, [[maybe_unused]] Timestamp time) {
        std::string msg = buf->retrieveAllAsString();
        conn->send(msg);
    }

    TcpServer server_;
    EventLoop * loop_;
};

int main([[maybe_unused]] int argc, [[maybe_unused]] char const * argv[]) {
    EventLoop loop;
    AnyAddress addr(8080);

    // Ctrl-C / SIGTERM 走 signalfd，优雅退出事件循环
    SignalSource shutdown(&loop, { SIGINT, SIGTERM }, [&loop](int sig) {
        LOG_INFO("received signal %d, shutting down", sig);
        loop.quit();
    });

    EchoServer server(&loop, addr, "EchoServer");

    server.start();
    loop.loop();
    return 0;
}
