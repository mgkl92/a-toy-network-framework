#ifndef MGKL_TLS_TLS_SESSION_H_
#define MGKL_TLS_TLS_SESSION_H_

#include <memory>
#include <string>

#include <openssl/ssl.h>

#include "mgkl/base/buffer.h"
#include "mgkl/base/non_copyable.h"
#include "mgkl/base/timestamp.h"
#include "mgkl/http/http_session.h"
#include "mgkl/net/callbacks.h"

namespace mgkl {

// 服务端 TLS 会话：在 TcpConnection 之上用 memory BIO 完成握手/加解密，
// 对 HTTP 层只暴露明文 HttpSession 接口。所有操作在连接 loop 线程。
class TlsSession : public HttpSession,
                   public std::enable_shared_from_this<TlsSession> {
 public:
  TlsSession(const TcpConnectionPtr& conn, SSL_CTX* ctx);

  ~TlsSession() override;

  bool Ok() const { return !failed_ && ssl_ != nullptr; }

  // 绑定底层连接的原始字节回调；由传输在通知上层前调用
  void Start();

  // 底层连接已关闭：清理并通知上层
  void NotifyClosed();

  EventLoop* GetLoop() const override;

  const std::string& Name() const override;

  void SetMessageCallback(const MessageCallback& cb) override;

  void SetCloseCallback(const CloseCallback& cb) override;

  bool Send(const std::string& data) override;

  void Shutdown() override;

  void ForceClose() override;

 private:
  void OnRaw(Buffer* buf, Timestamp receive_time);
  void Pump(Timestamp receive_time);
  bool AppendPending(const std::string& data, size_t offset);
  bool WritePlaintext(const std::string& data);
  void FlushCiphertext();
  void Fail(const char* where);

  static constexpr size_t kMaxPendingWriteBytes = 4 * 1024 * 1024;

  TcpConnectionPtr conn_;
  SSL* ssl_;
  Buffer plaintext_;
  MessageCallback message_callback_;
  CloseCallback close_callback_;
  std::string pending_write_;
  bool handshake_done_;
  bool failed_;
  bool shutdown_sent_;
};

}  // namespace mgkl

#endif  // MGKL_TLS_TLS_SESSION_H_
