#include "doctest.h"
#include "TcpClient.hpp"
#include "TcpConnection.hpp"
#include "TcpServer.hpp"
#include "EventLoopThread.hpp"
#include "AnyAddress.hpp"

#include <netinet/in.h>
#include <chrono>
#include <future>
#include <memory>
#include <string>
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

    std::promise<uint16_t> portReady;
    auto portFuture = portReady.get_future();
    std::promise<TcpServer *> serverReady;
    auto serverFuture = serverReady.get_future();

    sloop->runInLoop([&sloop, &portReady, &serverReady]() {
        auto * server = new TcpServer(sloop, AnyAddress(0, "127.0.0.1"), "echo");

        server->setMessageCallback([](const TcpConnectionPtr & conn, Buffer * buf, Timestamp) {
            conn->send(buf->retrieveAllAsString());
        });
        server->start();

        portReady.set_value(server->listenAddress().toPort());
        serverReady.set_value(server);
    });

    // 有界等待（2s 上限），不做无限忙轮询
    REQUIRE(portFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const uint16_t port = portFuture.get();
    CHECK(port > 0);

    EventLoop loop;
    TcpClient client(&loop, "127.0.0.1:" + std::to_string(port), "cli");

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

    // 在 loop 线程销毁 server，有界等待确认销毁完成
    TcpServer * server = serverFuture.get();
    std::promise<void> destroyed;
    auto destroyedFuture = destroyed.get_future();
    sloop->runInLoop([&server, &destroyed]() {
        delete server;
        destroyed.set_value();
    });
    REQUIRE(destroyedFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
}

TEST_CASE("TcpClient connects over IPv6 loopback ([::1]:port)") {
    EventLoopThread serverThread;
    EventLoop * sloop = serverThread.startLoop();

    std::promise<uint16_t> portReady;
    auto portFuture = portReady.get_future();
    std::promise<TcpServer *> serverReady;
    auto serverFuture = serverReady.get_future();

    sloop->runInLoop([&sloop, &portReady, &serverReady]() {
        auto * server = new TcpServer(sloop, AnyAddress(0, "::1"), "echo6");

        server->setMessageCallback([](const TcpConnectionPtr & conn, Buffer * buf, Timestamp) {
            conn->send(buf->retrieveAllAsString());
        });
        server->start();

        portReady.set_value(server->listenAddress().toPort());
        serverReady.set_value(server);
    });

    REQUIRE(portFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
    const uint16_t port = portFuture.get();
    REQUIRE(port > 0);

    EventLoop loop;
    TcpClient client(&loop, "[::1]:" + std::to_string(port), "cli6");

    std::string received;
    bool didConnect = false;

    client.setConnectionCallback([&loop, &didConnect](const TcpConnectionPtr & conn) {
        if (conn->connected()) {
            didConnect = true;
            conn->send("v6-hello\n");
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
    CHECK(received == "v6-hello\n");

    TcpServer * server = serverFuture.get();
    std::promise<void> destroyed;
    auto destroyedFuture = destroyed.get_future();
    sloop->runInLoop([&server, &destroyed]() {
        delete server;
        destroyed.set_value();
    });
    REQUIRE(destroyedFuture.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
}

TEST_CASE("TcpClient destruction mid-connect cancels watchdog and in-flight fd") {
    EventLoop loop;
    auto client = std::make_unique<TcpClient>(&loop, AnyAddress(9, "192.0.2.1"), "blackhole");
    client->connect();

    // loop 线程内销毁：stop 必须取消 30s 看门狗并回收在途 fd
    loop.runAfter(0.05, [&client, &loop]() {
        client.reset();
        loop.quit();
    });
    loop.runAfter(2.0, [&loop]() { loop.quit(); });  // 兜底

    loop.loop();
    CHECK(client == nullptr);
}

TEST_CASE("TcpConnection forceClose tears down both directions") {
    EventLoop loop;

    TcpServer server(&loop, AnyAddress(0, "127.0.0.1"), "force-close");
    server.setMessageCallback([](const TcpConnectionPtr &, Buffer * buf, Timestamp) {
        buf->retrieveAll();
    });
    server.start();

    TcpClient client(&loop, AnyAddress(server.listenAddress().toPort(), "127.0.0.1"), "fc-client");

    bool up = false;
    bool down = false;

    client.setConnectionCallback([&loop, &up, &down](const TcpConnectionPtr & conn) {
        if (conn->connected()) {
            up = true;
            conn->forceClose();
        } else if (up) {
            down = true;
            loop.quit();
        }
    });

    loop.runAfter(2.0, [&loop]() { loop.quit(); });
    client.connect();
    loop.loop();

    CHECK(up);
    CHECK(down);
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
