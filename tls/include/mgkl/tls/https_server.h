#ifndef MGKL_TLS_HTTPS_SERVER_H_
#define MGKL_TLS_HTTPS_SERVER_H_

#include <memory>
#include <string>

#include "mgkl/http/http_server.h"
#include "mgkl/tls/tls_context.h"

namespace mgkl {

// HTTPS 服务器：HttpServer + memory-BIO TLS 传输包装层。
// 服务端 TLS 1.2/1.3，无 ALPN/HTTP2；TLS 状态与 OpenSSL 仅存在于 mgkl_tls。
class HttpsServer : public HttpServer {
 public:
  HttpsServer(EventLoop* loop, const AnyAddress& listen_addr, std::string name,
              std::shared_ptr<TlsContext> context);
};

}  // namespace mgkl

#endif  // MGKL_TLS_HTTPS_SERVER_H_
