#include "tls_session.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>

#include <openssl/err.h>
#include <openssl/ssl.h>

#include "mgkl/log/logger.h"
#include "mgkl/net/tcp_connection.h"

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

}  // namespace

TlsSession::TlsSession(const TcpConnectionPtr& conn, SSL_CTX* ctx)
    : conn_(conn),
      ssl_(SSL_new(ctx)),
      handshake_done_(false),
      failed_(false),
      shutdown_sent_(false) {
  if (!ssl_) {
    LOG_ERROR("TlsSession: SSL_new failed: %s", SslErrorString().c_str());
    failed_ = true;
    return;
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

    LOG_ERROR("TlsSession: BIO_new failed: %s", SslErrorString().c_str());
    failed_ = true;
    return;
  }

  BIO_set_mem_eof_return(rbio, -1);
  BIO_set_mem_eof_return(wbio, -1);
  SSL_set_bio(ssl_, rbio, wbio);  // SSL 接管两个 BIO 的所有权
  SSL_set_accept_state(ssl_);
}

TlsSession::~TlsSession() {
  if (conn_) {
    conn_->SetMessageCallback(mgkl::MessageCallback());
  }

  if (ssl_) {
    SSL_free(ssl_);
  }
}

void TlsSession::Start() {
  if (!Ok()) {
    return;
  }

  std::weak_ptr<TlsSession> weak = shared_from_this();
  conn_->SetMessageCallback(
      [weak](const TcpConnectionPtr&, Buffer* buf, Timestamp ts) {
        if (auto self = weak.lock()) {
          self->OnRaw(buf, ts);
        }
      });
}

void TlsSession::NotifyClosed() {
  conn_->SetMessageCallback(mgkl::MessageCallback());
  CloseCallback cb = std::move(close_callback_);
  close_callback_ = CloseCallback();

  if (cb) {
    cb();
  }
}

EventLoop* TlsSession::GetLoop() const { return conn_->GetLoop(); }

const std::string& TlsSession::Name() const { return conn_->Name(); }

void TlsSession::SetMessageCallback(const MessageCallback& cb) {
  message_callback_ = cb;
}

void TlsSession::SetCloseCallback(const CloseCallback& cb) {
  close_callback_ = cb;
}

bool TlsSession::Send(const std::string& data) {
  if (failed_) {
    return false;
  }

  if (!handshake_done_) {
    return AppendPending(data, 0);
  }

  return WritePlaintext(data);
}

void TlsSession::Shutdown() {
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

void TlsSession::ForceClose() { conn_->ForceClose(); }

void TlsSession::OnRaw(Buffer* buf, Timestamp receive_time) {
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

void TlsSession::Pump(Timestamp receive_time) {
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

  if (plaintext_.ReadableBytes() > before && message_callback_) {
    message_callback_(plaintext_, receive_time);
  }
}

bool TlsSession::AppendPending(const std::string& data, size_t offset) {
  const size_t remaining = data.size() - offset;

  if (remaining > kMaxPendingWriteBytes - pending_write_.size()) {
    LOG_ERROR("TlsSession[%s]: pending write exceeds %zu bytes",
              conn_->Name().c_str(), kMaxPendingWriteBytes);
    failed_ = true;
    conn_->ForceClose();
    return false;
  }

  pending_write_.append(data.data() + offset, remaining);
  return true;
}

bool TlsSession::WritePlaintext(const std::string& data) {
  if (failed_) {
    return false;
  }

  if (!handshake_done_) {
    return AppendPending(data, 0);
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
      return AppendPending(data, offset);
    }

    Fail("SSL_write");
    return false;
  }

  FlushCiphertext();
  return true;
}

void TlsSession::FlushCiphertext() {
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

void TlsSession::Fail(const char* where) {
  if (failed_) {
    return;
  }

  failed_ = true;
  LOG_ERROR("TlsSession[%s]: %s failed: %s", conn_->Name().c_str(), where,
            SslErrorString().c_str());
  conn_->ForceClose();
}

}  // namespace mgkl
