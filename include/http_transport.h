#ifndef MGKL_INCLUDE_HTTP_TRANSPORT_H_
#define MGKL_INCLUDE_HTTP_TRANSPORT_H_

#include <memory>
#include <string>

#include "any_address.h"
#include "callbacks.h"
#include "non_copyable.h"

namespace mgkl {

// HttpServer 的传输抽象：明文 TCP 与 TLS 分别实现。
// 明文实现直接转发 TcpConnection；TLS 实现在连接之上做 memory-BIO 加解密。
class HttpTransport : NonCopyable {
 public:
  virtual ~HttpTransport() = default;

  virtual void SetConnectionCallback(const ConnectionCallback& cb) = 0;

  virtual void SetMessageCallback(const MessageCallback& cb) = 0;

  virtual void SetThreadNum(int num_threads) = 0;

  virtual void Start() = 0;

  virtual AnyAddress ListenAddress() const = 0;

  virtual void Send(const TcpConnectionPtr& conn, const std::string& data) = 0;

  virtual void Shutdown(const TcpConnectionPtr& conn) = 0;

  virtual void ForceClose(const TcpConnectionPtr& conn) = 0;
};

}  // namespace mgkl

#endif  // MGKL_INCLUDE_HTTP_TRANSPORT_H_
