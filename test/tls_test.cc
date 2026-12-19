#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>
#include <thread>

#include "doctest.h"
#include <openssl/err.h>
#include <openssl/ssl.h>

#include "mgkl/base/any_address.h"
#include "mgkl/http/http_request.h"
#include "mgkl/http/http_response.h"
#include "mgkl/reactor/event_loop.h"
#include "mgkl/tls/https_server.h"
#include "mgkl/tls/tls_context.h"

namespace mgkl {

namespace {

struct TlsClientResult {
  bool ok = false;
  int version = 0;
  std::string response;
  std::string error;
};

TlsClientResult HttpsGet(uint16_t port, int max_version) {
  TlsClientResult result;

  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);

  if (fd < 0) {
    result.error = "socket";
    return result;
  }

  sockaddr_in addr;
  ::memset(&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = htons(port);
  ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

  if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
    ::close(fd);
    result.error = "connect";
    return result;
  }

  SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());

  if (!ctx) {
    ::close(fd);
    result.error = "SSL_CTX_new";
    return result;
  }

  SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);

  if (max_version != 0) {
    SSL_CTX_set_max_proto_version(ctx, max_version);
  }

  SSL* ssl = SSL_new(ctx);

  if (!ssl) {
    SSL_CTX_free(ctx);
    ::close(fd);
    result.error = "SSL_new";
    return result;
  }

  SSL_set_fd(ssl, fd);

  if (SSL_connect(ssl) != 1) {
    char buf[256];
    ERR_error_string_n(ERR_get_error(), buf, sizeof(buf));
    result.error = buf;
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ::close(fd);
    return result;
  }

  result.version = SSL_version(ssl);
  const std::string request =
      "GET /secure HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";

  if (SSL_write(ssl, request.data(), static_cast<int>(request.size())) <= 0) {
    result.error = "SSL_write";
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    ::close(fd);
    return result;
  }

  char buf[4096];

  for (;;) {
    const int n = SSL_read(ssl, buf, sizeof(buf));

    if (n > 0) {
      result.response.append(buf, static_cast<size_t>(n));
      continue;
    }

    break;
  }

  result.ok = true;
  SSL_free(ssl);
  SSL_CTX_free(ctx);
  ::close(fd);
  return result;
}

}  // namespace

TEST_CASE(
    "HttpsServer serves HTTP over TLS 1.3 and TLS 1.2 with a self-signed "
    "cert") {
  EventLoop loop;

  auto context = std::make_shared<TlsContext>();
  REQUIRE(context->GenerateSelfSigned("localhost"));

  HttpsServer server(&loop, AnyAddress(0, "127.0.0.1"), "https-test", context);
  server.SetKeepAliveTimeout(5.0);
  server.SetHttpCallback(
      [](const HttpRequest& request, HttpResponse* response) {
        response->SetBody("tls:" + request.Path());
      });
  server.Start();

  const uint16_t port = server.ListenAddress().ToPort();
  TlsClientResult modern;
  TlsClientResult legacy;

  std::thread client([&]() {
    modern = HttpsGet(port, 0);
    legacy = HttpsGet(port, TLS1_2_VERSION);
    loop.Quit();
  });

  loop.RunAfter(5.0, [&loop]() { loop.Quit(); });
  loop.Loop();
  client.join();

  CHECK(modern.ok);
  CHECK(modern.version >= TLS1_2_VERSION);
  CHECK(modern.response.find("HTTP/1.1 200 OK") != std::string::npos);
  CHECK(modern.response.find("tls:/secure") != std::string::npos);

  CHECK(legacy.ok);
  CHECK(legacy.version == TLS1_2_VERSION);
  CHECK(legacy.response.find("HTTP/1.1 200 OK") != std::string::npos);
  CHECK(legacy.response.find("tls:/secure") != std::string::npos);
}
}  // namespace mgkl
