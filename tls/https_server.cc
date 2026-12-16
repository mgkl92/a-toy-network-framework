#include "https_server.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

#include <openssl/err.h>
#include <openssl/ssl.h>

#include "buffer.h"
#include "event_loop.h"
#include "http_transport.h"
#include "logger.h"
#include "tcp_connection.h"
#include "tcp_server.h"

namespace mgkl {

namespace {

std::string SslErrorString() {
  const unsigned long code = ERR_get_error();

  if (code == 0) {
    return "no OpenSSL error";
  }

  char buf[256];
  ERR_error_string_n(code, buf, sizeof(buf));
  return buf;
}

// TcpConnection 之上的 TLS 服务端会话：memory BIO 承载 OpenSSL 密文，
// 明文经 Buffer 交给上层（HttpServer/Codec）。所有操作在连接 loop 线程。
class TlsConnection : public std::enable_shared_from_this<TlsConnection>,
                      NonCopyable {
 public:
  using PlaintextCallback = MessageCallback;

  TlsConnection(const TcpConnectionPtr& conn, SSL_CTX* ctx)
      : conn_(conn),
        ssl_(SSL_new(ctx)),
        handshake_done_(false),
        failed_(false),
        shutdown_sent_(false) {
    if (!ssl_) {
      LOG_FATAL("TlsConnection: SSL_new failed: %s", SslErrorString().c_str());
    }

    BIO* rbio = BIO_new(BIO_s_mem());
    BIO* wbio = BIO_new(BIO_s_mem());

    if (!rbio || !wbio) {
      if (rbio) {
        BIO_free(rbio);
      }

      if (wbio) {
        BIO_free(wbio);
      }

      LOG_FATAL("TlsConnection: BIO_new failed: %s", SslErrorString().c_str());
    }

    BIO_set_mem_eof_return(rbio, -1);
    BIO_set_mem_eof_return(wbio, -1);
    SSL_set_bio(ssl_, rbio, wbio);  // SSL 接管两个 BIO 的所有权
    SSL_set_accept_state(ssl_);

    conn_->SetMessageCallback([this](const TcpConnectionPtr&, Buffer* buf,
                                     Timestamp ts) { OnRaw(buf, ts); });
  }

  ~TlsConnection() {
    if (conn_) {
      conn_->SetMessageCallback(MessageCallback());
    }

    if (ssl_) {
      SSL_free(ssl_);
    }
  }

  void SetPlaintextCallback(const PlaintextCallback& cb) {
    plaintext_callback_ = cb;
  }

  void Send(const std::string& data) {
    if (failed_) {
      return;
    }

    if (!handshake_done_) {
      pending_write_.append(data);
      return;
    }

    WritePlaintext(data);
  }

  void Shutdown() {
    if (failed_) {
      conn_->Shutdown();
      return;
    }

    if (!shutdown_sent_ && handshake_done_) {
      ERR_clear_error();
      SSL_shutdown(ssl_);
      FlushCiphertext();
      shutdown_sent_ = true;
    }

    conn_->Shutdown();
  }

 private:
  void OnRaw(Buffer* buf, Timestamp receive_time) {
    auto self = shared_from_this();

    if (failed_) {
      buf->RetrieveAll();
      return;
    }

    const std::string raw = buf->RetrieveAllAsString();

    if (!raw.empty()) {
      BIO* rbio = SSL_get_rbio(ssl_);
      size_t offset = 0;

      while (offset < raw.size()) {
        const int chunk =
            static_cast<int>(std::min<size_t>(raw.size() - offset, 16384));
        const int n = BIO_write(rbio, raw.data() + offset, chunk);

        if (n <= 0) {
          Fail("BIO_write");
          return;
        }

        offset += static_cast<size_t>(n);
      }
    }

    Pump(receive_time);
  }

  void Pump(Timestamp receive_time) {
    if (failed_) {
      return;
    }

    if (!handshake_done_) {
      ERR_clear_error();
      const int rc = SSL_do_handshake(ssl_);

      if (rc == 1) {
        handshake_done_ = true;
        FlushCiphertext();
      } else {
        const int err = SSL_get_error(ssl_, rc);
        FlushCiphertext();

        if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
          return;
        }

        Fail("handshake");
        return;
      }
    }

    if (!pending_write_.empty()) {
      std::string pending;
      pending.swap(pending_write_);
      WritePlaintext(pending);

      if (failed_) {
        return;
      }
    }

    const size_t before = plaintext_.ReadableBytes();
    char buf[16384];

    for (;;) {
      ERR_clear_error();
      const int n = SSL_read(ssl_, buf, sizeof(buf));

      if (n > 0) {
        plaintext_.Append(buf, static_cast<size_t>(n));
        continue;
      }

      const int err = SSL_get_error(ssl_, n);

      if (err == SSL_ERROR_WANT_READ || err == SSL_ERROR_WANT_WRITE) {
        break;
      }

      if (err == SSL_ERROR_ZERO_RETURN) {
        FlushCiphertext();
        Shutdown();
        return;
      }

      FlushCiphertext();
      Fail("SSL_read");
      return;
    }

    FlushCiphertext();

    if (plaintext_.ReadableBytes() > before && plaintext_callback_) {
      plaintext_callback_(conn_, &plaintext_, receive_time);
    }
  }

  void WritePlaintext(const std::string& data) {
    if (failed_) {
      return;
    }

    if (!handshake_done_) {
      pending_write_.append(data);
      return;
    }

    size_t offset = 0;

    while (offset < data.size()) {
      ERR_clear_error();
      const int chunk =
          static_cast<int>(std::min<size_t>(data.size() - offset, 16384));
      const int n = SSL_write(ssl_, data.data() + offset, chunk);

      if (n > 0) {
        offset += static_cast<size_t>(n);
        continue;
      }

      const int err = SSL_get_error(ssl_, n);

      if (err == SSL_ERROR_WANT_WRITE) {
        FlushCiphertext();
        continue;
      }

      if (err == SSL_ERROR_WANT_READ) {
        pending_write_.append(data.data() + offset, data.size() - offset);
        return;
      }

      Fail("SSL_write");
      return;
    }

    FlushCiphertext();
  }

  void FlushCiphertext() {
    BIO* wbio = SSL_get_wbio(ssl_);
    char buf[16384];

    for (;;) {
      const int n = BIO_read(wbio, buf, sizeof(buf));

      if (n <= 0) {
        break;
      }

      conn_->Send(std::string(buf, static_cast<size_t>(n)));
    }
  }

  void Fail(const char* where) {
    if (failed_) {
      return;
    }

    failed_ = true;
    LOG_ERROR("TlsConnection[%s]: %s failed: %s", conn_->Name().c_str(), where,
              SslErrorString().c_str());
    conn_->ForceClose();
  }

  TcpConnectionPtr conn_;
  SSL* ssl_;
  Buffer plaintext_;
  PlaintextCallback plaintext_callback_;
  std::string pending_write_;
  bool handshake_done_;
  bool failed_;
  bool shutdown_sent_;
};

class TlsServerTransport : public HttpTransport {
 public:
  TlsServerTransport(EventLoop* loop, const AnyAddress& listen_addr,
                     std::string name, std::shared_ptr<TlsContext> ctx)
      : ctx_(std::move(ctx)), server_(loop, listen_addr, std::move(name)) {
    if (!ctx_) {
      LOG_FATAL("TlsServerTransport: null TlsContext");
    }

    server_.SetConnectionCallback(
        [this](const TcpConnectionPtr& conn) { OnRawConnection(conn); });
    server_.SetMessageCallback(MessageCallback());
  }

  ~TlsServerTransport() override {
    server_.SetConnectionCallback(ConnectionCallback());
    server_.SetMessageCallback(MessageCallback());
  }

  void SetConnectionCallback(const ConnectionCallback& cb) override {
    connection_callback_ = cb;
  }

  void SetMessageCallback(const MessageCallback& cb) override {
    message_callback_ = cb;
  }

  void SetThreadNum(int num_threads) override {
    server_.SetThreadNum(num_threads);
  }

  void Start() override { server_.Start(); }

  AnyAddress ListenAddress() const override { return server_.ListenAddress(); }

  void Send(const TcpConnectionPtr& conn, const std::string& data) override {
    std::shared_ptr<TlsConnection> session = FindSession(conn);

    if (session) {
      session->Send(data);
    }
  }

  void Shutdown(const TcpConnectionPtr& conn) override {
    std::shared_ptr<TlsConnection> session = FindSession(conn);

    if (session) {
      session->Shutdown();
    } else {
      conn->Shutdown();
    }
  }

  void ForceClose(const TcpConnectionPtr& conn) override { conn->ForceClose(); }

 private:
  void OnRawConnection(const TcpConnectionPtr& conn) {
    if (conn->Connected()) {
      auto session =
          std::make_shared<TlsConnection>(conn, ctx_->NativeHandle());
      session->SetPlaintextCallback([this](const TcpConnectionPtr& c,
                                           Buffer* buf,
                                           Timestamp receive_time) {
        if (message_callback_) {
          message_callback_(c, buf, receive_time);
        }
      });

      {
        std::lock_guard<std::mutex> lock(mutex_);
        sessions_[conn.get()] = session;
      }

      if (connection_callback_) {
        connection_callback_(conn);
      }
    } else {
      std::shared_ptr<TlsConnection> session;

      {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = sessions_.find(conn.get());

        if (it != sessions_.end()) {
          session = it->second;
          sessions_.erase(it);
        }
      }

      if (connection_callback_) {
        connection_callback_(conn);
      }
    }
  }

  std::shared_ptr<TlsConnection> FindSession(const TcpConnectionPtr& conn) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = sessions_.find(conn.get());
    return it == sessions_.end() ? std::shared_ptr<TlsConnection>()
                                 : it->second;
  }

  std::shared_ptr<TlsContext> ctx_;
  ConnectionCallback connection_callback_;
  MessageCallback message_callback_;
  std::mutex mutex_;
  std::unordered_map<const TcpConnection*, std::shared_ptr<TlsConnection>>
      sessions_;
  TcpServer server_;
};

std::unique_ptr<HttpTransport> MakeTlsTransport(
    EventLoop* loop, const AnyAddress& listen_addr, std::string name,
    std::shared_ptr<TlsContext> context) {
  return std::unique_ptr<HttpTransport>(new TlsServerTransport(
      loop, listen_addr, std::move(name), std::move(context)));
}

}  // namespace

HttpsServer::HttpsServer(EventLoop* loop, const AnyAddress& listen_addr,
                         std::string name, std::shared_ptr<TlsContext> context)
    : HttpServer(loop, MakeTlsTransport(loop, listen_addr, std::move(name),
                                        std::move(context))) {}

}  // namespace mgkl
