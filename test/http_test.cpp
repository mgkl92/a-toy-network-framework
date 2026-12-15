#include "doctest.h"
#include "AnyAddress.hpp"
#include "Buffer.hpp"
#include "EventLoop.hpp"
#include "HttpCodec.hpp"
#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include "HttpServer.hpp"
#include "TcpClient.hpp"
#include "TcpConnection.hpp"
#include "Timestamp.hpp"

#include <chrono>
#include <string>
#include <vector>

using namespace mgkl;

namespace {

std::string rawRequest(const std::string & path, const std::string & extraHeaders = "") {
    return "GET " + path + " HTTP/1.1\r\nHost: test\r\n" + extraHeaders + "\r\n";
}

size_t occurrences(const std::string & haystack, const std::string & needle) {
    size_t count = 0;

    for (size_t pos = 0; (pos = haystack.find(needle, pos)) != std::string::npos; pos += needle.size()) {
        ++count;
    }

    return count;
}

}  // namespace

TEST_CASE("HttpRequest parses request line, headers, body and keep-alive") {
    HttpRequest request;
    REQUIRE(request.parse(
        "POST /echo HTTP/1.1\r\nHost: example\r\nContent-Length: 5\r\n\r\nhello"));
    CHECK(request.method() == "POST");
    CHECK(request.path() == "/echo");
    CHECK(request.version() == "HTTP/1.1");
    CHECK(request.header("host") == "example");
    CHECK(request.body() == "hello");
    CHECK(request.keepAlive());

    HttpRequest closing;
    REQUIRE(closing.parse("GET / HTTP/1.1\r\nConnection: close\r\n\r\n"));
    CHECK_FALSE(closing.keepAlive());

    HttpRequest http10;
    REQUIRE(http10.parse("GET / HTTP/1.0\r\n\r\n"));
    CHECK_FALSE(http10.keepAlive());

    HttpRequest http10KeepAlive;
    REQUIRE(http10KeepAlive.parse("GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n"));
    CHECK(http10KeepAlive.keepAlive());
}

TEST_CASE("HttpRequest rejects malformed requests") {
    HttpRequest request;
    CHECK_FALSE(request.parse("GET / HTTP/1.1\r\nHost example\r\n\r\n"));
    CHECK_FALSE(request.parse(
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n"));
    CHECK_FALSE(request.parse("POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\nhi"));
    CHECK_FALSE(request.parse("garbage"));
}

TEST_CASE("HttpCodec decodes split, pipelined and body-bearing requests") {
    HttpCodec codec;
    const std::string first = rawRequest("/a");
    const std::string second =
        "POST /b HTTP/1.1\r\nHost: test\r\nContent-Length: 3\r\n\r\nabc";

    Buffer buffer;
    std::vector<std::string> got;

    buffer.append(first.data(), first.size());
    buffer.append(second.data(), 5);
    CHECK(codec.decode(buffer, Timestamp::now(), [&](const CodecMessage & msg, Timestamp) {
        got.push_back(msg.payload);
    }));
    REQUIRE(got.size() == 1);
    CHECK(got[0] == first);

    buffer.append(second.data() + 5, second.size() - 5);
    CHECK(codec.decode(buffer, Timestamp::now(), [&](const CodecMessage & msg, Timestamp) {
        got.push_back(msg.payload);
    }));
    REQUIRE(got.size() == 2);
    CHECK(got[1] == second);
    CHECK(buffer.readableBytes() == 0);

    // 两个完整请求在同一次 decode 中切出（pipelining）
    Buffer pipelined;
    const std::string all = first + second;
    pipelined.append(all.data(), all.size());
    got.clear();
    CHECK(codec.decode(pipelined, Timestamp::now(), [&](const CodecMessage & msg, Timestamp) {
        got.push_back(msg.payload);
    }));
    REQUIRE(got.size() == 2);
    CHECK(got[0] == first);
    CHECK(got[1] == second);
}

TEST_CASE("HttpCodec rejects unsupported transfer encoding and oversized bodies") {
    HttpCodec codec;
    Buffer chunked;
    const std::string chunkedRequest =
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n";
    chunked.append(chunkedRequest.data(), chunkedRequest.size());
    CHECK_FALSE(codec.decode(chunked, Timestamp::now(), [](const CodecMessage &, Timestamp) {}));

    Buffer oversized;
    const std::string huge =
        "POST / HTTP/1.1\r\nContent-Length: " + std::to_string(HttpCodec::kMaxBodyBytes + 1) +
        "\r\n\r\n";
    oversized.append(huge.data(), huge.size());
    CHECK_FALSE(codec.decode(oversized, Timestamp::now(), [](const CodecMessage &, Timestamp) {}));
}

TEST_CASE("HttpCodec encode returns the wire bytes unchanged") {
    HttpCodec codec;
    const std::string wire = "HTTP/1.1 200 OK\r\ncontent-length: 2\r\n\r\nok";
    CHECK(codec.encode(CodecMessage { 0, wire }) == wire);
}

TEST_CASE("HttpServer pipelines keep-alive requests and honors Connection: close") {
    EventLoop loop;
    HttpServer server(&loop, AnyAddress(0, "127.0.0.1"), "http-e2e");
    server.setKeepAliveTimeout(5.0);

    int handled = 0;
    server.setHttpCallback([&](const HttpRequest & request, HttpResponse * response) {
        ++handled;
        response->setBody(request.path());
    });
    server.start();

    TcpClient client(&loop, AnyAddress(server.listenAddress().toPort(), "127.0.0.1"), "http-cli");
    std::string received;
    bool down = false;

    client.setConnectionCallback([&](const TcpConnectionPtr & conn) {
        if (conn->connected()) {
            const std::string requests =
                rawRequest("/a") + rawRequest("/b", "Connection: close\r\n");
            conn->send(requests);
        } else {
            down = true;
            loop.quit();
        }
    });

    client.setMessageCallback([&](const TcpConnectionPtr &, Buffer * buf, Timestamp) {
        received += buf->retrieveAllAsString();
    });

    loop.runAfter(3.0, [&loop]() { loop.quit(); });
    client.connect();
    loop.loop();

    CHECK(handled == 2);
    CHECK(down);
    CHECK(occurrences(received, "HTTP/1.1 200") == 2);
    CHECK(received.find("/a") != std::string::npos);
    CHECK(received.find("/b") != std::string::npos);
    CHECK(received.find("/a") < received.find("/b"));
    CHECK(received.find("connection: close") != std::string::npos);
}

TEST_CASE("HttpServer closes idle keep-alive connections") {
    EventLoop loop;
    HttpServer server(&loop, AnyAddress(0, "127.0.0.1"), "http-idle");
    server.setKeepAliveTimeout(0.2);
    server.setHttpCallback([](const HttpRequest &, HttpResponse * response) {
        response->setBody("ok");
    });
    server.start();

    TcpClient client(&loop, AnyAddress(server.listenAddress().toPort(), "127.0.0.1"), "idle-cli");
    bool up = false;
    bool down = false;
    std::string received;

    client.setConnectionCallback([&](const TcpConnectionPtr & conn) {
        if (conn->connected()) {
            up = true;
            const std::string request = rawRequest("/");
            conn->send(request);
        } else {
            down = true;
            loop.quit();
        }
    });

    client.setMessageCallback([&](const TcpConnectionPtr &, Buffer * buf, Timestamp) {
        received += buf->retrieveAllAsString();
    });

    loop.runAfter(3.0, [&loop]() { loop.quit(); });
    client.connect();
    loop.loop();

    CHECK(up);
    CHECK(down);
    CHECK(received.find("HTTP/1.1 200") != std::string::npos);
}
