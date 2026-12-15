#pragma once

#include "HttpServer.hpp"
#include "TlsContext.hpp"

#include <memory>
#include <string>

namespace mgkl {

// HTTPS 服务器：HttpServer + memory-BIO TLS 传输包装层。
// 服务端 TLS 1.2/1.3，无 ALPN/HTTP2；TLS 状态与 OpenSSL 仅存在于 mgkl_tls。
class HttpsServer: public HttpServer {
public:
    HttpsServer(EventLoop * loop,
                const AnyAddress & listenAddr,
                std::string name,
                std::shared_ptr<TlsContext> context);
};

}  // namespace mgkl
