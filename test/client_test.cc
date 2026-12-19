#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <future>
#include <memory>
#include <string>

#include "doctest.h"

#include "mgkl/base/any_address.h"
#include "mgkl/net/tcp_client.h"
#include "mgkl/net/tcp_connection.h"
#include "mgkl/net/tcp_server.h"
#include "mgkl/reactor/event_loop_thread.h"

namespace mgkl {

namespace {

// 借一次 ephemeral bind 拿到一个大概率空闲的端口
uint16_t GrabFreePort() {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  ::bind(fd, (sockaddr*)&a, sizeof(a));
  socklen_t len = sizeof(a);
  ::getsockname(fd, (sockaddr*)&a, &len);
  uint16_t port = ntohs(a.sin_port);
  ::close(fd);
  return port;
}

}  // namespace

TEST_CASE("TcpClient connects to server (host:port) and echoes") {
  EventLoopThread server_thread;
  EventLoop* sloop = server_thread.StartLoop();

  std::promise<uint16_t> port_ready;
  auto port_future = port_ready.get_future();
  std::promise<TcpServer*> server_ready;
  auto server_future = server_ready.get_future();

  sloop->RunInLoop([&sloop, &port_ready, &server_ready]() {
    auto* server = new TcpServer(sloop, AnyAddress(0, "127.0.0.1"), "echo");

    server->SetMessageCallback(
        [](const TcpConnectionPtr& conn, Buffer* buf, Timestamp) {
          conn->Send(buf->RetrieveAllAsString());
        });
    server->Start();

    port_ready.set_value(server->ListenAddress().ToPort());
    server_ready.set_value(server);
  });

  // 有界等待（2s 上限），不做无限忙轮询
  REQUIRE(port_future.wait_for(std::chrono::seconds(2)) ==
          std::future_status::ready);
  const uint16_t port = port_future.get();
  CHECK(port > 0);

  EventLoop loop;
  TcpClient client(&loop, "127.0.0.1:" + std::to_string(port), "cli");

  std::string received;
  bool did_connect = false;

  client.SetConnectionCallback(
      [&loop, &did_connect](const TcpConnectionPtr& conn) {
        if (conn->Connected()) {
          did_connect = true;
          conn->Send("hello-client\n");
        } else if (did_connect) {
          loop.Quit();
        }
      });

  client.SetMessageCallback(
      [&received](const TcpConnectionPtr& conn, Buffer* buf, Timestamp) {
        received = buf->RetrieveAllAsString();
        conn->Shutdown();
      });

  loop.RunAfter(5.0, [&loop]() { loop.Quit(); });
  client.Connect();
  loop.Loop();

  CHECK(did_connect);
  CHECK(received == "hello-client\n");

  // 在 loop 线程销毁 server，有界等待确认销毁完成
  TcpServer* server = server_future.get();
  std::promise<void> destroyed;
  auto destroyed_future = destroyed.get_future();
  sloop->RunInLoop([&server, &destroyed]() {
    delete server;
    destroyed.set_value();
  });
  REQUIRE(destroyed_future.wait_for(std::chrono::seconds(2)) ==
          std::future_status::ready);
}

TEST_CASE("TcpClient connects over IPv6 loopback ([::1]:port)") {
  EventLoopThread server_thread;
  EventLoop* sloop = server_thread.StartLoop();

  std::promise<uint16_t> port_ready;
  auto port_future = port_ready.get_future();
  std::promise<TcpServer*> server_ready;
  auto server_future = server_ready.get_future();

  sloop->RunInLoop([&sloop, &port_ready, &server_ready]() {
    auto* server = new TcpServer(sloop, AnyAddress(0, "::1"), "echo6");

    server->SetMessageCallback(
        [](const TcpConnectionPtr& conn, Buffer* buf, Timestamp) {
          conn->Send(buf->RetrieveAllAsString());
        });
    server->Start();

    port_ready.set_value(server->ListenAddress().ToPort());
    server_ready.set_value(server);
  });

  REQUIRE(port_future.wait_for(std::chrono::seconds(2)) ==
          std::future_status::ready);
  const uint16_t port = port_future.get();
  REQUIRE(port > 0);

  EventLoop loop;
  TcpClient client(&loop, "[::1]:" + std::to_string(port), "cli6");

  std::string received;
  bool did_connect = false;

  client.SetConnectionCallback(
      [&loop, &did_connect](const TcpConnectionPtr& conn) {
        if (conn->Connected()) {
          did_connect = true;
          conn->Send("v6-hello\n");
        } else if (did_connect) {
          loop.Quit();
        }
      });

  client.SetMessageCallback(
      [&received](const TcpConnectionPtr& conn, Buffer* buf, Timestamp) {
        received = buf->RetrieveAllAsString();
        conn->Shutdown();
      });

  loop.RunAfter(5.0, [&loop]() { loop.Quit(); });
  client.Connect();
  loop.Loop();

  CHECK(did_connect);
  CHECK(received == "v6-hello\n");

  TcpServer* server = server_future.get();
  std::promise<void> destroyed;
  auto destroyed_future = destroyed.get_future();
  sloop->RunInLoop([&server, &destroyed]() {
    delete server;
    destroyed.set_value();
  });
  REQUIRE(destroyed_future.wait_for(std::chrono::seconds(2)) ==
          std::future_status::ready);
}

TEST_CASE(
    "TcpClient destruction mid-connect cancels watchdog and in-flight fd") {
  EventLoop loop;
  auto client = std::make_unique<TcpClient>(&loop, AnyAddress(9, "192.0.2.1"),
                                            "blackhole");
  client->Connect();

  // loop 线程内销毁：stop 必须取消 30s 看门狗并回收在途 fd
  loop.RunAfter(0.05, [&client, &loop]() {
    client.reset();
    loop.Quit();
  });
  loop.RunAfter(2.0, [&loop]() { loop.Quit(); });  // 兜底

  loop.Loop();
  CHECK(client == nullptr);
}

TEST_CASE("TcpConnection forceClose tears down both directions") {
  EventLoop loop;

  TcpServer server(&loop, AnyAddress(0, "127.0.0.1"), "force-close");
  server.SetMessageCallback([](const TcpConnectionPtr&, Buffer* buf,
                               Timestamp) { buf->RetrieveAll(); });
  server.Start();

  TcpClient client(&loop,
                   AnyAddress(server.ListenAddress().ToPort(), "127.0.0.1"),
                   "fc-client");

  bool up = false;
  bool down = false;

  client.SetConnectionCallback(
      [&loop, &up, &down](const TcpConnectionPtr& conn) {
        if (conn->Connected()) {
          up = true;
          conn->ForceClose();
        } else if (up) {
          down = true;
          loop.Quit();
        }
      });

  loop.RunAfter(2.0, [&loop]() { loop.Quit(); });
  client.Connect();
  loop.Loop();

  CHECK(up);
  CHECK(down);
}

TEST_CASE("TcpClient retries until server appears") {
  const uint16_t free_port = GrabFreePort();

  EventLoop loop;
  TcpClient client(&loop, AnyAddress(free_port, "127.0.0.1"), "retry-cli");
  client.EnableRetry();

  bool did_connect = false;

  client.SetConnectionCallback(
      [&loop, &did_connect](const TcpConnectionPtr& conn) {
        if (conn->Connected()) {
          did_connect = true;
          loop.Quit();
        }
      });

  TcpServer* server = nullptr;

  loop.RunAfter(0.4, [&]() {
    server = new TcpServer(&loop, AnyAddress(free_port, "127.0.0.1"), "late");
    server->Start();
  });

  loop.RunAfter(6.0, [&loop]() { loop.Quit(); });
  client.Connect();
  loop.Loop();

  // loop 已停且线程即 loop 线程：可在当前线程销毁
  delete server;
  CHECK(did_connect);
}

TEST_CASE("TcpClient ignores an unparsable server address") {
  EventLoop loop;
  TcpClient client(&loop, "not-a-host-port", "bad-addr");
  bool failed = false;
  client.SetConnectionCallback([&](const TcpConnectionPtr& conn) {
    if (!conn->Connected()) {
      failed = true;
    }
  });

  client.Connect();
  loop.RunAfter(0.05, [&loop]() { loop.Quit(); });
  loop.Loop();

  CHECK_FALSE(client.Connected());
  CHECK_FALSE(failed);
}

TEST_CASE("TcpServer Start reports bind failure") {
  EventLoop loop;
  TcpServer first(&loop, AnyAddress(0, "127.0.0.1"), "first");
  REQUIRE(first.Start().Ok());

  const uint16_t port = first.ListenAddress().ToPort();
  TcpServer second(&loop, AnyAddress(port, "127.0.0.1"), "second");
  const Status status = second.Start();

  CHECK_FALSE(status.Ok());
  CHECK(status.code == ErrorCode::kBind);
}

}  // namespace mgkl
