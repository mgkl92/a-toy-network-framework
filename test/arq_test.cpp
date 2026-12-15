#include "doctest.h"
#include "AnyAddress.hpp"
#include "ArqSession.hpp"
#include "DgramServer.hpp"
#include "EventLoop.hpp"
#include "Timestamp.hpp"

#include <string>
#include <vector>

using namespace mgkl;

namespace {

std::string patterned(size_t bytes) {
    std::string message(bytes, '\0');

    for (size_t i = 0; i < bytes; ++i) {
        message[i] = static_cast<char>('a' + (i % 26));
    }

    return message;
}

struct LossRun {
    bool received = false;
    bool payloadOk = false;
    ArqSession::Stats client;
    ArqSession::Stats server;
};

// 通过一个可丢包的 UDP relay 跑单向消息；dropIndex 从 1 计数，0 表示不丢
LossRun runLossy(size_t messageBytes, int dropIndex) {
    LossRun result;
    EventLoop loop;

    ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "arq-loss-srv");
    ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "arq-loss-cli");
    DgramServer relay(&loop, AnyAddress(0, "127.0.0.1"), "arq-relay");

    const std::string expected = patterned(messageBytes);

    server.setMessageCallback([&](const std::string & message) {
        result.received = true;
        result.payloadOk = (message == expected);
        loop.quit();
    });

    AnyAddress clientAddr;
    bool haveClient = false;
    int clientDatagrams = 0;

    relay.setMessageCallback([&](const AnyAddress & from, const char * data, size_t len, Timestamp) {
        if (!haveClient || from.toIpPort() == clientAddr.toIpPort()) {
            clientAddr = from;
            haveClient = true;

            if (++clientDatagrams == dropIndex) {
                return;
            }

            relay.sendTo(server.localAddress(), data, len);
        } else {
            relay.sendTo(clientAddr, data, len);
        }
    });
    relay.start();

    client.connect(relay.localAddress());
    client.send(expected);

    loop.runAfter(3.0, [&loop]() { loop.quit(); });
    loop.loop();

    result.client = client.stats();
    result.server = server.stats();
    return result;
}

}  // namespace

TEST_CASE("ArqSession delivers a fragmented message and echoes it") {
    EventLoop loop;

    ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "arq-echo-srv");
    server.setMessageCallback([&server](const std::string & message) {
        server.send(message);
    });

    ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "arq-echo-cli");
    std::string got;
    bool hit = false;

    client.setMessageCallback([&](const std::string & message) {
        got = message;
        hit = true;
        loop.quit();
    });

    const std::string message = patterned(5000);
    client.connect(server.localAddress());
    client.send(message);

    loop.runAfter(3.0, [&loop]() { loop.quit(); });
    loop.loop();

    CHECK(hit);
    CHECK(got == message);
    CHECK(client.stats().messagesSent == 1);
    CHECK(client.stats().packetsSent >= 5);
    CHECK(client.stats().messagesReceived == 1);
    CHECK(server.stats().messagesReceived == 1);
    CHECK(server.stats().messagesSent == 1);
}

TEST_CASE("ArqSession preserves message boundaries including empty messages") {
    EventLoop loop;

    ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "arq-boundary-srv");
    ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "arq-boundary-cli");

    std::vector<std::string> got;
    server.setMessageCallback([&](const std::string & message) {
        got.push_back(message);

        if (got.size() == 3) {
            loop.quit();
        }
    });

    client.connect(server.localAddress());
    client.send("alpha");
    client.send(patterned(3000));
    client.send("");

    loop.runAfter(3.0, [&loop]() { loop.quit(); });
    loop.loop();

    REQUIRE(got.size() == 3);
    CHECK(got[0] == "alpha");
    CHECK(got[1] == patterned(3000));
    CHECK(got[2].empty());
}

TEST_CASE("ArqSession RTO retransmits a lost tail packet") {
    const LossRun run = runLossy(2 * 1200 + 10, 2);  // 3 fragments, drop #2

    CHECK(run.received);
    CHECK(run.payloadOk);
    CHECK(run.client.packetsRetransmitted >= 1);
    CHECK(run.client.rtoFires >= 1);
    CHECK(run.client.fastRetransmits == 0);  // 只有一个重复 ACK
}

TEST_CASE("ArqSession fast-retransmits after three duplicate ACKs") {
    const LossRun run = runLossy(5 * 1200, 2);  // 5 fragments, drop #2

    CHECK(run.received);
    CHECK(run.payloadOk);
    CHECK(run.client.fastRetransmits >= 1);
    CHECK(run.client.rtoFires == 0);  // 3 个重复 ACK 应在 RTO 前触发
}

TEST_CASE("ArqSession fills the 32-packet sliding window") {
    EventLoop loop;

    ArqSession server(&loop, AnyAddress(0, "127.0.0.1"), "arq-window-srv");
    ArqSession client(&loop, AnyAddress(0, "127.0.0.1"), "arq-window-cli");

    bool hit = false;
    server.setMessageCallback([&](const std::string & message) {
        hit = (message == patterned(40 * 1200));
        loop.quit();
    });

    client.connect(server.localAddress());
    client.send(patterned(40 * 1200));  // 40 片，超过 32 的发送窗口

    loop.runAfter(3.0, [&loop]() { loop.quit(); });
    loop.loop();

    CHECK(hit);
    CHECK(client.stats().packetsSent == 40);
    CHECK(server.stats().packetsReceived == 40);
}
