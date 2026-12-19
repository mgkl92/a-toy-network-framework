#include <chrono>
#include <string>

#include "doctest.h"

#include "mgkl/base/any_address.h"
#include "mgkl/base/timestamp.h"
#include "mgkl/net/dgram_client.h"
#include "mgkl/net/dgram_server.h"
#include "mgkl/reactor/event_loop.h"

namespace mgkl {

TEST_CASE("DgramServer echoes IPv4 datagrams and reports peer addresses") {
  EventLoop loop;

  DgramServer server(&loop, AnyAddress(0, "127.0.0.1"), "udp-echo");
  std::string server_got;
  AnyAddress server_saw_peer;

  server.SetMessageCallback(
      [&](const AnyAddress& peer, const char* data, size_t len, Timestamp) {
        server_saw_peer = peer;
        server_got.assign(data, len);
        server.SendTo(peer, data, len);
      });
  server.Start();

  DgramClient client(&loop, "udp-client");
  std::string client_got;
  AnyAddress client_saw_peer;
  bool hit = false;

  client.SetMessageCallback(
      [&](const AnyAddress& peer, const char* data, size_t len, Timestamp) {
        client_saw_peer = peer;
        client_got.assign(data, len);
        hit = true;
        loop.Quit();
      });

  const std::string msg = "hello-udp";
  client.SendTo(server.LocalAddress(), msg.data(), msg.size());
  loop.RunAfter(2.0, [&loop]() { loop.Quit(); });
  loop.Loop();

  CHECK(hit);
  CHECK(server_got == msg);
  CHECK(client_got == msg);
  CHECK(server.LocalAddress().ToPort() > 0);
  CHECK(client.LocalAddress().ToPort() > 0);
  CHECK(server_saw_peer.ToIp() == "127.0.0.1");
  CHECK(server_saw_peer.ToPort() == client.LocalAddress().ToPort());
  CHECK(client_saw_peer.ToPort() == server.LocalAddress().ToPort());
}

TEST_CASE("DgramServer echoes IPv6 datagrams") {
  EventLoop loop;

  DgramServer server(&loop, AnyAddress(0, "::1"), "udp-echo6");
  std::string server_got;

  server.SetMessageCallback(
      [&](const AnyAddress& peer, const char* data, size_t len, Timestamp) {
        server_got.assign(data, len);
        server.SendTo(peer, data, len);
      });
  server.Start();

  DgramClient client(&loop, AnyAddress(0, "::1"), "udp-client6");
  std::string client_got;
  bool hit = false;

  client.SetMessageCallback(
      [&](const AnyAddress&, const char* data, size_t len, Timestamp) {
        client_got.assign(data, len);
        hit = true;
        loop.Quit();
      });

  const std::string msg = "v6-datagram";
  client.SendTo(server.LocalAddress(), msg.data(), msg.size());
  loop.RunAfter(2.0, [&loop]() { loop.Quit(); });
  loop.Loop();

  CHECK(hit);
  CHECK(server_got == msg);
  CHECK(client_got == msg);
  CHECK(server.LocalAddress().Family() == AF_INET6);
  CHECK(client.LocalAddress().Family() == AF_INET6);
}

TEST_CASE("DgramEndpoint round-trips an empty datagram") {
  EventLoop loop;

  DgramServer server(&loop, AnyAddress(0, "127.0.0.1"), "udp-empty");
  bool server_hit = false;

  server.SetMessageCallback(
      [&](const AnyAddress& peer, const char* data, size_t len, Timestamp) {
        server_hit = true;
        server.SendTo(peer, data, len);
      });
  server.Start();

  DgramClient client(&loop, "udp-empty-client");
  bool client_hit = false;

  client.SetMessageCallback(
      [&](const AnyAddress&, const char*, size_t len, Timestamp) {
        CHECK(len == 0);
        client_hit = true;
        loop.Quit();
      });

  client.SendTo(server.LocalAddress(), "", 0);
  loop.RunAfter(2.0, [&loop]() { loop.Quit(); });
  loop.Loop();

  CHECK(server_hit);
  CHECK(client_hit);
}
}  // namespace mgkl
