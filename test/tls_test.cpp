#include "doctest.h"
#include "AnyAddress.hpp"
#include "EventLoop.hpp"
#include "HttpRequest.hpp"
#include "HttpResponse.hpp"
#include "HttpsServer.hpp"
#include "TlsContext.hpp"

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <string>
#include <thread>

using namespace mgkl;

namespace {

struct TlsClientResult {
    bool ok = false;
    int version = 0;
    std::string response;
    std::string error;
};

TlsClientResult httpsGet(uint16_t port, int maxVersion) {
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

    if (::connect(fd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        result.error = "connect";
        return result;
    }

    SSL_CTX * ctx = SSL_CTX_new(TLS_client_method());

    if (!ctx) {
        ::close(fd);
        result.error = "SSL_CTX_new";
        return result;
    }

    SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr);

    if (maxVersion != 0) {
        SSL_CTX_set_max_proto_version(ctx, maxVersion);
    }

    SSL * ssl = SSL_new(ctx);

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

TEST_CASE("HttpsServer serves HTTP over TLS 1.3 and TLS 1.2 with a self-signed cert") {
    EventLoop loop;

    auto context = std::make_shared<TlsContext>();
    REQUIRE(context->generateSelfSigned("localhost"));

    HttpsServer server(&loop, AnyAddress(0, "127.0.0.1"), "https-test", context);
    server.setKeepAliveTimeout(5.0);
    server.setHttpCallback([](const HttpRequest & request, HttpResponse * response) {
        response->setBody("tls:" + request.path());
    });
    server.start();

    const uint16_t port = server.listenAddress().toPort();
    TlsClientResult modern;
    TlsClientResult legacy;

    std::thread client([&]() {
        modern = httpsGet(port, 0);
        legacy = httpsGet(port, TLS1_2_VERSION);
        loop.quit();
    });

    loop.runAfter(5.0, [&loop]() { loop.quit(); });
    loop.loop();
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
