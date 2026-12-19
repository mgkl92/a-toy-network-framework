#ifndef MGKL_TLS_TLS_CONTEXT_H_
#define MGKL_TLS_TLS_CONTEXT_H_

#include <string>

#include <openssl/ssl.h>

#include "mgkl/base/non_copyable.h"
#include "mgkl/base/status.h"

namespace mgkl {

// 服务端 TLS 上下文：TLS 1.2/1.3 only，不配置 ALPN/HTTP2。
class TlsContext : NonCopyable {
 public:
  TlsContext();

  ~TlsContext();

  bool LoadCertificate(const std::string& cert_file,
                       const std::string& key_file);

  // 生成临时自签证书（CN + localhost/127.0.0.1/::1 SAN），用于 demo 与测试
  bool GenerateSelfSigned(const std::string& common_name = "localhost");

  SSL_CTX* NativeHandle() const { return ctx_; }

  bool Ok() const { return error_.Ok() && ctx_ != nullptr; }

  const Status& Error() const { return error_; }

 private:
  SSL_CTX* ctx_;
  Status error_;
};

}  // namespace mgkl

#endif  // MGKL_TLS_TLS_CONTEXT_H_
