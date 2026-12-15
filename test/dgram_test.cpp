#include "doctest.h"
#include "AnyAddress.hpp"
#include "DgramClient.hpp"
#include "DgramServer.hpp"
#include "EventLoop.hpp"
#include "Timestamp.hpp"

#include <chrono>
#include <string>

using namespace mgkl;

TEST_CASE("DgramServer echoes IPv4 datagrams and reports peer addresses") {
    EventLoop loop;

    DgramServer server(&loop, AnyAddress(0, "127.0.0.1"), "udp-echo");
    std::string serverGot;
    AnyAddress serverSawPeer;

    server.setMessageCallback([&](const AnyAddress & peer, const char * data, size_t len, Timestamp) {
        serverSawPeer = peer;
        serverGot.assign(data, len);
        server.sendTo(peer, data, len);
    });
    server.start();

    DgramClient client(&loop, "udp-client");
    std::string clientGot;
    AnyAddress clientSawPeer;
    bool hit = false;

    client.setMessageCallback([&](const AnyAddress & peer, const char * data, size_t len, Timestamp) {
        clientSawPeer = peer;
        clientGot.assign(data, len);
        hit = true;
        loop.quit();
    });

    const std::string msg = "hello-udp";
    client.sendTo(server.localAddress(), msg.data(), msg.size());
    loop.runAfter(2.0, [&loop]() { loop.quit(); });
    loop.loop();

    CHECK(hit);
    CHECK(serverGot == msg);
    CHECK(clientGot == msg);
    CHECK(server.localAddress().toPort() > 0);
    CHECK(client.localAddress().toPort() > 0);
    CHECK(serverSawPeer.toIp() == "127.0.0.1");
    CHECK(serverSawPeer.toPort() == client.localAddress().toPort());
    CHECK(clientSawPeer.toPort() == server.localAddress().toPort());
}

TEST_CASE("DgramServer echoes IPv6 datagrams") {
    EventLoop loop;

    DgramServer server(&loop, AnyAddress(0, "::1"), "udp-echo6");
    std::string serverGot;

    server.setMessageCallback([&](const AnyAddress & peer, const char * data, size_t len, Timestamp) {
        serverGot.assign(data, len);
        server.sendTo(peer, data, len);
    });
    server.start();

    DgramClient client(&loop, AnyAddress(0, "::1"), "udp-client6");
    std::string clientGot;
    bool hit = false;

    client.setMessageCallback([&](const AnyAddress &, const char * data, size_t len, Timestamp) {
        clientGot.assign(data, len);
        hit = true;
        loop.quit();
    });

    const std::string msg = "v6-datagram";
    client.sendTo(server.localAddress(), msg.data(), msg.size());
    loop.runAfter(2.0, [&loop]() { loop.quit(); });
    loop.loop();

    CHECK(hit);
    CHECK(serverGot == msg);
    CHECK(clientGot == msg);
    CHECK(server.localAddress().family() == AF_INET6);
    CHECK(client.localAddress().family() == AF_INET6);
}

TEST_CASE("DgramEndpoint round-trips an empty datagram") {
    EventLoop loop;

    DgramServer server(&loop, AnyAddress(0, "127.0.0.1"), "udp-empty");
    bool serverHit = false;

    server.setMessageCallback([&](const AnyAddress & peer, const char * data, size_t len, Timestamp) {
        serverHit = true;
        server.sendTo(peer, data, len);
    });
    server.start();

    DgramClient client(&loop, "udp-empty-client");
    bool clientHit = false;

    client.setMessageCallback([&](const AnyAddress &, const char *, size_t len, Timestamp) {
        CHECK(len == 0);
        clientHit = true;
        loop.quit();
    });

    client.sendTo(server.localAddress(), "", 0);
    loop.runAfter(2.0, [&loop]() { loop.quit(); });
    loop.loop();

    CHECK(serverHit);
    CHECK(clientHit);
}
