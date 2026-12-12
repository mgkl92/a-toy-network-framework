#include "doctest.h"
#include "TcpClient.hpp"
#include "TcpConnection.hpp"
#include "TcpServer.hpp"
#include "EventLoopThread.hpp"
#include "AnyAddress.hpp"

#include <netinet/in.h>
#include <chrono>
#include <atomic>
#include <string>
#include <thread>
#include <sys/socket.h>
#include <unistd.h>

using namespace mgkl;

namespace {

// 借一次 ephemeral bind 拿到一个大概率空闲的端口
uint16_t grabFreePort() {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    ::bind(fd, (sockaddr *)&a, sizeof(a));
    socklen_t len = sizeof(a);
    ::getsockname(fd, (sockaddr *)&a, &len);
    uint16_t port = ntohs(a.sin_port);
    ::close(fd);
    return port;
}

}  // namespace

TEST_CASE("TcpClient connects to server (host:port) and echoes") {
    EventLoopThread serverThread;
    EventLoop * sloop = serverThread.startLoop();

    std::atomic<uint16_t> port { 0 };

    sloop->runInLoop([&port, sloop]() {
        static TcpServer * server = nullptr;

        if (server == nullptr) {
            server = new TcpServer(sloop, AnyAddress(0, "127.0.0.1"), "echo");

            server->setMessageCallback([](const TcpConnectionPtr & conn, Buffer * buf, Timestamp) {
                conn->send(buf->retrieveAllAsString());
            });
            server->start();
        }

        port = server->listenAddress().toPort();
    });

    while (port.load() == 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    EventLoop loop;
    TcpClient client(&loop, "127.0.0.1:" + std::to_string(port.load()), "cli");

    std::string received;
    bool didConnect = false;

    client.setConnectionCallback([&loop, &didConnect](const TcpConnectionPtr & conn) {
        if (conn->connected()) {
            didConnect = true;
            conn->send("hello-client\n");
        } else if (didConnect) {
            loop.quit();
        }
    });

    client.setMessageCallback([&received](const TcpConnectionPtr & conn, Buffer * buf, Timestamp) {
        received = buf->retrieveAllAsString();
        conn->shutdown();
    });

    loop.runAfter(5.0, [&loop]() { loop.quit(); });
    client.connect();
    loop.loop();

    CHECK(didConnect);
    CHECK(received == "hello-client\n");
}

TEST_CASE("TcpClient retries until server appears") {
    const uint16_t freePort = grabFreePort();

    EventLoop loop;
    TcpClient client(&loop, AnyAddress(freePort, "127.0.0.1"), "retry-cli");
    client.enableRetry();

    bool didConnect = false;

    client.setConnectionCallback([&loop, &didConnect](const TcpConnectionPtr & conn) {
        if (conn->connected()) {
            didConnect = true;
            loop.quit();
        }
    });

    TcpServer * server = nullptr;

    loop.runAfter(0.4, [&]() {
        server = new TcpServer(&loop, AnyAddress(freePort, "127.0.0.1"), "late");
        server->start();
    });

    loop.runAfter(6.0, [&loop]() { loop.quit(); });
    client.connect();
    loop.loop();

    // loop 已停且线程即 loop 线程：可在当前线程销毁
    delete server;
    CHECK(didConnect);
}
