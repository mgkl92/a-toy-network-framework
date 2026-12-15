#pragma once

#include "NonCopyable.hpp"

#include <string>

#include <openssl/ssl.h>

namespace mgkl {

// 服务端 TLS 上下文：TLS 1.2/1.3 only，不配置 ALPN/HTTP2。
class TlsContext: NonCopyable {
public:
    TlsContext();

    ~TlsContext();

    bool loadCertificate(const std::string & certFile, const std::string & keyFile);

    // 生成临时自签证书（CN + localhost/127.0.0.1/::1 SAN），用于 demo 与测试
    bool generateSelfSigned(const std::string & commonName = "localhost");

    SSL_CTX * nativeHandle() const {
        return ctx_;
    }

private:
    SSL_CTX * ctx_;
};

}  // namespace mgkl
