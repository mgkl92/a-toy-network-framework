#include <chrono>
#include <string>
#include <vector>

#include "doctest.h"

#include "any_address.h"
#include "buffer.h"
#include "event_loop.h"
#include "http_codec.h"
#include "http_request.h"
#include "http_response.h"
#include "http_server.h"
#include "tcp_client.h"
#include "tcp_connection.h"
#include "timestamp.h"

namespace mgkl {

namespace {

std::string RawRequest(const std::string& path,
                       const std::string& extra_headers = "") {
  return "GET " + path + " HTTP/1.1\r\nHost: test\r\n" + extra_headers + "\r\n";
}

size_t Occurrences(const std::string& haystack, const std::string& needle) {
  size_t count = 0;

  for (size_t pos = 0; (pos = haystack.find(needle, pos)) != std::string::npos;
       pos += needle.size()) {
    ++count;
  }

  return count;
}

}  // namespace

TEST_CASE("HttpRequest parses request line, headers, body and keep-alive") {
  HttpRequest request;
  REQUIRE(
      request.Parse("POST /echo HTTP/1.1\r\nHost: example\r\nContent-Length: "
                    "5\r\n\r\nhello"));
  CHECK(request.Method() == "POST");
  CHECK(request.Path() == "/echo");
  CHECK(request.Version() == "HTTP/1.1");
  CHECK(request.Header("host") == "example");
  CHECK(request.Body() == "hello");
  CHECK(request.KeepAlive());

  HttpRequest closing;
  REQUIRE(closing.Parse("GET / HTTP/1.1\r\nConnection: close\r\n\r\n"));
  CHECK_FALSE(closing.KeepAlive());

  HttpRequest http10;
  REQUIRE(http10.Parse("GET / HTTP/1.0\r\n\r\n"));
  CHECK_FALSE(http10.KeepAlive());

  HttpRequest http10_keep_alive;
  REQUIRE(http10_keep_alive.Parse(
      "GET / HTTP/1.0\r\nConnection: keep-alive\r\n\r\n"));
  CHECK(http10_keep_alive.KeepAlive());
}

TEST_CASE("HttpRequest rejects malformed requests") {
  HttpRequest request;
  CHECK_FALSE(request.Parse("GET / HTTP/1.1\r\nHost example\r\n\r\n"));
  CHECK_FALSE(request.Parse(
      "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n"));
  CHECK_FALSE(request.Parse("POST / HTTP/1.1\r\nContent-Length: 5\r\n\r\nhi"));
  CHECK_FALSE(request.Parse("garbage"));
}

TEST_CASE("HttpCodec decodes split, pipelined and body-bearing requests") {
  HttpCodec codec;
  const std::string first = RawRequest("/a");
  const std::string second =
      "POST /b HTTP/1.1\r\nHost: test\r\nContent-Length: 3\r\n\r\nabc";

  Buffer buffer;
  std::vector<std::string> got;

  buffer.Append(first.data(), first.size());
  buffer.Append(second.data(), 5);
  CHECK(codec.Decode(
      buffer, Timestamp::Now(),
      [&](const CodecMessage& msg, Timestamp) { got.push_back(msg.payload); }));
  REQUIRE(got.size() == 1);
  CHECK(got[0] == first);

  buffer.Append(second.data() + 5, second.size() - 5);
  CHECK(codec.Decode(
      buffer, Timestamp::Now(),
      [&](const CodecMessage& msg, Timestamp) { got.push_back(msg.payload); }));
  REQUIRE(got.size() == 2);
  CHECK(got[1] == second);
  CHECK(buffer.ReadableBytes() == 0);

  // 两个完整请求在同一次 decode 中切出（pipelining）
  Buffer pipelined;
  const std::string all = first + second;
  pipelined.Append(all.data(), all.size());
  got.clear();
  CHECK(codec.Decode(
      pipelined, Timestamp::Now(),
      [&](const CodecMessage& msg, Timestamp) { got.push_back(msg.payload); }));
  REQUIRE(got.size() == 2);
  CHECK(got[0] == first);
  CHECK(got[1] == second);
}

TEST_CASE(
    "HttpCodec rejects unsupported transfer encoding and oversized bodies") {
  HttpCodec codec;
  Buffer chunked;
  const std::string chunked_request =
      "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n";
  chunked.Append(chunked_request.data(), chunked_request.size());
  CHECK_FALSE(codec.Decode(chunked, Timestamp::Now(),
                           [](const CodecMessage&, Timestamp) {}));

  Buffer oversized;
  const std::string huge = "POST / HTTP/1.1\r\nContent-Length: " +
                           std::to_string(HttpCodec::kMaxBodyBytes + 1) +
                           "\r\n\r\n";
  oversized.Append(huge.data(), huge.size());
  CHECK_FALSE(codec.Decode(oversized, Timestamp::Now(),
                           [](const CodecMessage&, Timestamp) {}));
}

TEST_CASE("HttpCodec encode returns the wire bytes unchanged") {
  HttpCodec codec;
  const std::string wire = "HTTP/1.1 200 OK\r\ncontent-length: 2\r\n\r\nok";
  CHECK(codec.Encode(CodecMessage{0, wire}) == wire);
}

TEST_CASE(
    "HttpServer pipelines keep-alive requests and honors Connection: close") {
  EventLoop loop;
  HttpServer server(&loop, AnyAddress(0, "127.0.0.1"), "http-e2e");
  server.SetKeepAliveTimeout(5.0);

  int handled = 0;
  server.SetHttpCallback(
      [&](const HttpRequest& request, HttpResponse* response) {
        ++handled;
        response->SetBody(request.Path());
      });
  server.Start();

  TcpClient client(&loop,
                   AnyAddress(server.ListenAddress().ToPort(), "127.0.0.1"),
                   "http-cli");
  std::string received;
  bool down = false;

  client.SetConnectionCallback([&](const TcpConnectionPtr& conn) {
    if (conn->Connected()) {
      const std::string requests =
          RawRequest("/a") + RawRequest("/b", "Connection: close\r\n");
      conn->Send(requests);
    } else {
      down = true;
      loop.Quit();
    }
  });

  client.SetMessageCallback(
      [&](const TcpConnectionPtr&, Buffer* buf, Timestamp) {
        received += buf->RetrieveAllAsString();
      });

  loop.RunAfter(3.0, [&loop]() { loop.Quit(); });
  client.Connect();
  loop.Loop();

  CHECK(handled == 2);
  CHECK(down);
  CHECK(Occurrences(received, "HTTP/1.1 200") == 2);
  CHECK(received.find("/a") != std::string::npos);
  CHECK(received.find("/b") != std::string::npos);
  CHECK(received.find("/a") < received.find("/b"));
  CHECK(received.find("connection: close") != std::string::npos);
}

TEST_CASE("HttpServer closes idle keep-alive connections") {
  EventLoop loop;
  HttpServer server(&loop, AnyAddress(0, "127.0.0.1"), "http-idle");
  server.SetKeepAliveTimeout(0.2);
  server.SetHttpCallback([](const HttpRequest&, HttpResponse* response) {
    response->SetBody("ok");
  });
  server.Start();

  TcpClient client(&loop,
                   AnyAddress(server.ListenAddress().ToPort(), "127.0.0.1"),
                   "idle-cli");
  bool up = false;
  bool down = false;
  std::string received;

  client.SetConnectionCallback([&](const TcpConnectionPtr& conn) {
    if (conn->Connected()) {
      up = true;
      const std::string request = RawRequest("/");
      conn->Send(request);
    } else {
      down = true;
      loop.Quit();
    }
  });

  client.SetMessageCallback(
      [&](const TcpConnectionPtr&, Buffer* buf, Timestamp) {
        received += buf->RetrieveAllAsString();
      });

  loop.RunAfter(3.0, [&loop]() { loop.Quit(); });
  client.Connect();
  loop.Loop();

  CHECK(up);
  CHECK(down);
  CHECK(received.find("HTTP/1.1 200") != std::string::npos);
}
}  // namespace mgkl
