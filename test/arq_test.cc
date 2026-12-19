#include <string>
#include <vector>

#include "doctest.h"

#include "mgkl/base/any_address.h"
#include "mgkl/base/timestamp.h"
#include "mgkl/net/arq_session.h"
#include "mgkl/net/dgram_server.h"
#include "mgkl/reactor/event_loop.h"

namespace mgkl {

namespace {

std::string Patterned(size_t bytes) {
  std::string message(bytes, '\0');

  for (size_t i = 0; i < bytes; ++i) {
    message[i] = static_cast<char>('a' + (i % 26));
  }

  return message;
}

struct LossRun {
  bool received = false;
  bool payload_ok = false;
  ArqSession::Stats client;
  ArqSession::Stats server;
};

// 通过一个可丢包的 UDP relay 跑单向消息；dropIndex 从 1 计数，0 表示不丢
LossRun RunLossy(size_t message_bytes, int drop_index) {
  LossRun result;
  EventLoop loop;

  ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "arq-loss-srv");
  ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "arq-loss-cli");
  DgramServer relay(&loop, AnyAddress(0, "127.0.0.1"), "arq-relay");

  const std::string expected = Patterned(message_bytes);

  server.SetMessageCallback([&](const std::string& message) {
    result.received = true;
    result.payload_ok = (message == expected);
    loop.Quit();
  });

  AnyAddress client_addr;
  bool have_client = false;
  int client_datagrams = 0;

  relay.SetMessageCallback(
      [&](const AnyAddress& from, const char* data, size_t len, Timestamp) {
        if (!have_client || from.ToIpPort() == client_addr.ToIpPort()) {
          client_addr = from;
          have_client = true;

          if (++client_datagrams == drop_index) {
            return;
          }

          relay.SendTo(server.LocalAddress(), data, len);
        } else {
          relay.SendTo(client_addr, data, len);
        }
      });
  relay.Start();

  client.Connect(relay.LocalAddress());
  client.Send(expected);

  loop.RunAfter(3.0, [&loop]() { loop.Quit(); });
  loop.Loop();

  result.client = client.stats();
  result.server = server.stats();
  return result;
}

}  // namespace

TEST_CASE("ArqSession delivers a fragmented message and echoes it") {
  EventLoop loop;

  ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "arq-echo-srv");
  server.SetMessageCallback(
      [&server](const std::string& message) { server.Send(message); });

  ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "arq-echo-cli");
  std::string got;
  bool hit = false;

  client.SetMessageCallback([&](const std::string& message) {
    got = message;
    hit = true;
    loop.Quit();
  });

  const std::string message = Patterned(5000);
  client.Connect(server.LocalAddress());
  client.Send(message);

  loop.RunAfter(3.0, [&loop]() { loop.Quit(); });
  loop.Loop();

  CHECK(hit);
  CHECK(got == message);
  CHECK(client.stats().messages_sent == 1);
  CHECK(client.stats().packets_sent >= 5);
  CHECK(client.stats().messages_received == 1);
  CHECK(server.stats().messages_received == 1);
  CHECK(server.stats().messages_sent == 1);
}

TEST_CASE("ArqSession preserves message boundaries including empty messages") {
  EventLoop loop;

  ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "arq-boundary-srv");
  ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "arq-boundary-cli");

  std::vector<std::string> got;
  server.SetMessageCallback([&](const std::string& message) {
    got.push_back(message);

    if (got.size() == 3) {
      loop.Quit();
    }
  });

  client.Connect(server.LocalAddress());
  client.Send("alpha");
  client.Send(Patterned(3000));
  client.Send("");

  loop.RunAfter(3.0, [&loop]() { loop.Quit(); });
  loop.Loop();

  REQUIRE(got.size() == 3);
  CHECK(got[0] == "alpha");
  CHECK(got[1] == Patterned(3000));
  CHECK(got[2].empty());
}

TEST_CASE("ArqSession RTO retransmits a lost tail packet") {
  const LossRun run = RunLossy(2 * 1200 + 10, 2);  // 3 fragments, drop #2

  CHECK(run.received);
  CHECK(run.payload_ok);
  CHECK(run.client.packets_retransmitted >= 1);
  CHECK(run.client.rto_fires >= 1);
  CHECK(run.client.fast_retransmits == 0);  // 只有一个重复 ACK
}

TEST_CASE("ArqSession fast-retransmits after three duplicate ACKs") {
  const LossRun run = RunLossy(5 * 1200, 2);  // 5 fragments, drop #2

  CHECK(run.received);
  CHECK(run.payload_ok);
  CHECK(run.client.fast_retransmits >= 1);
  CHECK(run.client.rto_fires == 0);  // 3 个重复 ACK 应在 RTO 前触发
}

TEST_CASE(
    "ArqSession resets reassembly between sequential fragmented messages") {
  EventLoop loop;

  ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "arq-seq-srv");
  ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "arq-seq-cli");

  std::vector<std::string> got;
  const int kCount = 10;

  server.SetMessageCallback([&](const std::string& message) {
    got.push_back(message);

    if (got.size() == static_cast<size_t>(kCount)) {
      loop.Quit();
    }
  });

  client.Connect(server.LocalAddress());

  for (int i = 0; i < kCount; ++i) {
    client.Send(Patterned(5000 + static_cast<size_t>(i) * 7));
  }

  loop.RunAfter(3.0, [&loop]() { loop.Quit(); });
  loop.Loop();

  REQUIRE(got.size() == static_cast<size_t>(kCount));

  for (int i = 0; i < kCount; ++i) {
    CHECK(got[i] == Patterned(5000 + static_cast<size_t>(i) * 7));
  }
  CHECK(server.stats().messages_received == static_cast<uint64_t>(kCount));
  CHECK(server.stats().invalid_fragments == 0);
}

TEST_CASE("ArqSession fills the 32-packet sliding window") {
  EventLoop loop;

  ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "arq-window-srv");
  ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "arq-window-cli");

  bool hit = false;
  server.SetMessageCallback([&](const std::string& message) {
    hit = (message == Patterned(40 * 1200));
    loop.Quit();
  });

  client.Connect(server.LocalAddress());
  client.Send(Patterned(40 * 1200));  // 40 片，超过 32 的发送窗口

  loop.RunAfter(3.0, [&loop]() { loop.Quit(); });
  loop.Loop();

  CHECK(hit);
  CHECK(client.stats().packets_sent == 40);
  CHECK(server.stats().packets_received == 40);
}
}  // namespace mgkl
